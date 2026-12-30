#include "ImageDecoder.h"

#include <propvarutil.h>
#include <shlwapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>

namespace {

// EXIF Orientation (1..8) を読み取る
uint16_t ReadExifOrientation(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(&reader)) || !reader) return 1;

    static constexpr const wchar_t* kQueries[] = {
        L"System.Photo.Orientation",
        L"/app1/ifd/{ushort=274}",
        L"/ifd/{ushort=274}",
        L"/app1/{ushort=0}/{ushort=274}",
    };

    for (const wchar_t* q : kQueries) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(reader->GetMetadataByName(q, &v))) {
            uint16_t ori = 1;
            if (v.vt == VT_UI2) ori = v.uiVal;
            else if (v.vt == VT_UI4) ori = static_cast<uint16_t>(v.ulVal);
            else if (v.vt == VT_I2) ori = static_cast<uint16_t>(v.iVal);
            else if (v.vt == VT_I4) ori = static_cast<uint16_t>(v.lVal);
            PropVariantClear(&v);
            if (ori >= 1 && ori <= 8) return ori;
        } else {
            PropVariantClear(&v);
        }
    }
    return 1;
}

bool OrientationSwapsDims(uint16_t ori) {
    return ori == 5 || ori == 6 || ori == 7 || ori == 8;
}

// 32bpp PBGRA バッファに対して EXIF Orientation (2..8) をメモリ上で高速適用
// （IWICBitmapFlipRotator を未キャッシュ JPEG に直結すると行ごとに全再デコードして数秒〜十数秒固まるため自前処理）
void ApplyExifOrientationInMemory(std::vector<uint8_t>& pixels, int& w, int& h, uint16_t ori) {
    if (ori <= 1 || ori > 8 || w <= 0 || h <= 0) return;
    const int sw = w, sh = h;
    const bool swap = OrientationSwapsDims(ori);
    const int dw = swap ? sh : sw;
    const int dh = swap ? sw : sh;

    std::vector<uint8_t> out(static_cast<size_t>(dw) * dh * 4);
    const auto* src = reinterpret_cast<const uint32_t*>(pixels.data());
    auto* dst = reinterpret_cast<uint32_t*>(out.data());

    if (!swap) {
        if (ori == 2) {
            for (int y = 0; y < sh; ++y) {
                const uint32_t* sr = src + static_cast<size_t>(y) * sw;
                uint32_t* dr = dst + static_cast<size_t>(y) * dw;
                for (int x = 0; x < sw; ++x) dr[sw - 1 - x] = sr[x];
            }
        } else if (ori == 3) {
            for (int y = 0; y < sh; ++y) {
                const uint32_t* sr = src + static_cast<size_t>(y) * sw;
                uint32_t* dr = dst + static_cast<size_t>(sh - 1 - y) * dw;
                for (int x = 0; x < sw; ++x) dr[sw - 1 - x] = sr[x];
            }
        } else if (ori == 4) {
            for (int y = 0; y < sh; ++y) {
                std::memcpy(dst + static_cast<size_t>(sh - 1 - y) * dw,
                            src + static_cast<size_t>(y) * sw,
                            static_cast<size_t>(sw) * 4);
            }
        }
    } else {
        // キャッシュ効率を高める 32x32 ブロック転置
        constexpr int kTile = 32;
        for (int ty = 0; ty < sh; ty += kTile) {
            const int yEnd = std::min(sh, ty + kTile);
            for (int tx = 0; tx < sw; tx += kTile) {
                const int xEnd = std::min(sw, tx + kTile);
                if (ori == 5) {
                    for (int y = ty; y < yEnd; ++y) {
                        const uint32_t* sr = src + static_cast<size_t>(y) * sw;
                        for (int x = tx; x < xEnd; ++x)
                            dst[static_cast<size_t>(x) * dw + y] = sr[x];
                    }
                } else if (ori == 6) {
                    for (int y = ty; y < yEnd; ++y) {
                        const uint32_t* sr = src + static_cast<size_t>(y) * sw;
                        const int dx = sh - 1 - y;
                        for (int x = tx; x < xEnd; ++x)
                            dst[static_cast<size_t>(x) * dw + dx] = sr[x];
                    }
                } else if (ori == 7) {
                    for (int y = ty; y < yEnd; ++y) {
                        const uint32_t* sr = src + static_cast<size_t>(y) * sw;
                        const int dx = sh - 1 - y;
                        for (int x = tx; x < xEnd; ++x)
                            dst[static_cast<size_t>(sw - 1 - x) * dw + dx] = sr[x];
                    }
                } else if (ori == 8) {
                    for (int y = ty; y < yEnd; ++y) {
                        const uint32_t* sr = src + static_cast<size_t>(y) * sw;
                        for (int x = tx; x < xEnd; ++x)
                            dst[static_cast<size_t>(sw - 1 - x) * dw + y] = sr[x];
                    }
                }
            }
        }
    }

    pixels = std::move(out);
    w = dw;
    h = dh;
}

bool ReadFileAllBytes(const std::wstring& path, std::vector<uint8_t>& out, size_t maxBytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(h, &li) || li.QuadPart <= 0 || static_cast<uint64_t>(li.QuadPart) > maxBytes) {
        CloseHandle(h);
        return false;
    }
    out.resize(static_cast<size_t>(li.QuadPart));
    DWORD got = 0;
    const BOOL ok = ReadFile(h, out.data(), static_cast<DWORD>(out.size()), &got, nullptr);
    CloseHandle(h);
    if (!ok || got != out.size()) {
        out.clear();
        return false;
    }
    return true;
}

// SVG ヘッダから width/height または viewBox を軽量パース
bool ParseSvgDimensions(const std::wstring& path, int& outW, int& outH) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[4097]{};
    DWORD got = 0;
    ReadFile(h, buf, 4096, &got, nullptr);
    CloseHandle(h);
    if (got == 0) return false;
    std::string head(buf, got);

    auto extractNumber = [&](const char* attr) -> double {
        std::string key = std::string(attr) + "=";
        size_t pos = head.find(key);
        if (pos == std::string::npos) return 0.0;
        pos += key.size();
        while (pos < head.size() && (head[pos] == ' ' || head[pos] == '"' || head[pos] == '\'')) ++pos;
        char* end = nullptr;
        double val = std::strtod(head.c_str() + pos, &end);
        if (end && *end == '%') return 0.0;
        return val > 0.0 ? val : 0.0;
    };

    double w = extractNumber("width");
    double h2 = extractNumber("height");

    if (w <= 0.0 || h2 <= 0.0) {
        size_t vb = head.find("viewBox");
        if (vb != std::string::npos) {
            size_t q = head.find_first_of("\"'", vb);
            if (q != std::string::npos) {
                double vals[4]{};
                const char* p = head.c_str() + q + 1;
                int cnt = 0;
                while (*p && *p != '"' && *p != '\'' && cnt < 4) {
                    while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
                    char* end = nullptr;
                    double v = std::strtod(p, &end);
                    if (end == p) break;
                    vals[cnt++] = v;
                    p = end;
                }
                if (cnt == 4 && vals[2] > 0.0 && vals[3] > 0.0) {
                    w = vals[2];
                    h2 = vals[3];
                }
            }
        }
    }

    if (w <= 0.0 || h2 <= 0.0) {
        outW = 512;
        outH = 512;
    } else {
        outW = std::clamp(static_cast<int>(std::lround(w)), 1, 16384);
        outH = std::clamp(static_cast<int>(std::lround(h2)), 1, 16384);
    }
    return true;
}

bool QueryMetaUInt(IWICMetadataQueryReader* r, const wchar_t* q, uint32_t& out) {
    PROPVARIANT v;
    PropVariantInit(&v);
    if (FAILED(r->GetMetadataByName(q, &v))) {
        PropVariantClear(&v);
        return false;
    }
    bool ok = true;
    switch (v.vt) {
    case VT_UI1: out = v.bVal; break;
    case VT_UI2: out = v.uiVal; break;
    case VT_UI4: out = v.ulVal; break;
    case VT_I2:  out = static_cast<uint32_t>(v.iVal); break;
    case VT_I4:  out = static_cast<uint32_t>(v.lVal); break;
    default: ok = false; break;
    }
    PropVariantClear(&v);
    return ok;
}

// 32bpp PBGRA の src を canvas の (left, top) にアルファ合成
void BlendRectPremul(uint8_t* dst, int dstW, int dstH,
                     const uint8_t* src, int srcW, int srcH,
                     int left, int top) {
    const int x0 = std::max(0, left);
    const int y0 = std::max(0, top);
    const int x1 = std::min(dstW, left + srcW);
    const int y1 = std::min(dstH, top + srcH);
    for (int y = y0; y < y1; ++y) {
        const uint8_t* srow = src + static_cast<size_t>(y - top) * srcW * 4;
        uint8_t* drow = dst + static_cast<size_t>(y) * dstW * 4;
        for (int x = x0; x < x1; ++x) {
            const uint8_t* sp = srow + (x - left) * 4;
            uint8_t* dp = drow + x * 4;
            const uint32_t sa = sp[3];
            if (sa == 255) {
                dp[0] = sp[0];
                dp[1] = sp[1];
                dp[2] = sp[2];
                dp[3] = 255;
            } else if (sa > 0) {
                const uint32_t inv = 255 - sa;
                dp[0] = static_cast<uint8_t>(std::min<uint32_t>(255, sp[0] + (dp[0] * inv + 127) / 255));
                dp[1] = static_cast<uint8_t>(std::min<uint32_t>(255, sp[1] + (dp[1] * inv + 127) / 255));
                dp[2] = static_cast<uint8_t>(std::min<uint32_t>(255, sp[2] + (dp[2] * inv + 127) / 255));
                dp[3] = static_cast<uint8_t>(std::min<uint32_t>(255, sa + (dp[3] * inv + 127) / 255));
            }
        }
    }
}

void ClearRect(uint8_t* dst, int dstW, int dstH, int left, int top, int w, int h) {
    const int x0 = std::max(0, left);
    const int y0 = std::max(0, top);
    const int x1 = std::min(dstW, left + w);
    const int y1 = std::min(dstH, top + h);
    for (int y = y0; y < y1; ++y) {
        std::memset(dst + (static_cast<size_t>(y) * dstW + x0) * 4, 0, static_cast<size_t>(x1 - x0) * 4);
    }
}

DecodedImagePtr DecodeAnimatedGif(IWICImagingFactory* factory, IWICBitmapDecoder* decoder, UINT frameCount) {
    auto img = std::make_shared<DecodedImage>();

    // 論理画面サイズを取得
    uint32_t canvasW = 0, canvasH = 0;
    {
        ComPtr<IWICMetadataQueryReader> gmeta;
        if (SUCCEEDED(decoder->GetMetadataQueryReader(&gmeta)) && gmeta) {
            QueryMetaUInt(gmeta.Get(), L"/logscrdesc/Width", canvasW);
            QueryMetaUInt(gmeta.Get(), L"/logscrdesc/Height", canvasH);
        }
    }
    if (canvasW == 0 || canvasH == 0) {
        ComPtr<IWICBitmapFrameDecode> f0;
        if (SUCCEEDED(decoder->GetFrame(0, &f0)) && f0) {
            f0->GetSize(&canvasW, &canvasH);
        }
    }
    if (canvasW == 0 || canvasH == 0 || canvasW > 8192 || canvasH > 8192) {
        img->failed = true;
        img->error = L"GIF サイズが不正です";
        return img;
    }

    img->width = static_cast<int>(canvasW);
    img->height = static_cast<int>(canvasH);

    const size_t canvasBytes = static_cast<size_t>(canvasW) * canvasH * 4;
    // 極端に巨大なアニメ GIF でメモリを使いすぎないよう上限を設ける
    const size_t kMaxAnimBytes = 192ULL * 1024 * 1024;
    const UINT maxFrames = std::min<UINT>(frameCount, static_cast<UINT>(std::max<size_t>(1, kMaxAnimBytes / std::max<size_t>(1, canvasBytes))));

    std::vector<uint8_t> canvas(canvasBytes, 0);
    std::vector<uint8_t> savedCanvas;
    std::vector<uint8_t> frameBuf;

    for (UINT i = 0; i < maxFrames; ++i) {
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(i, &frame)) || !frame) break;

        UINT fw = 0, fh = 0;
        if (FAILED(frame->GetSize(&fw, &fh)) || fw == 0 || fh == 0) continue;

        uint32_t left = 0, top = 0, delayCs = 10, disposal = 0;
        ComPtr<IWICMetadataQueryReader> fmeta;
        if (SUCCEEDED(frame->GetMetadataQueryReader(&fmeta)) && fmeta) {
            QueryMetaUInt(fmeta.Get(), L"/imgdesc/Left", left);
            QueryMetaUInt(fmeta.Get(), L"/imgdesc/Top", top);
            QueryMetaUInt(fmeta.Get(), L"/grctlext/Delay", delayCs);
            QueryMetaUInt(fmeta.Get(), L"/grctlext/Disposal", disposal);
        }

        ComPtr<IWICFormatConverter> conv;
        if (FAILED(factory->CreateFormatConverter(&conv))) break;
        if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                    WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            continue;
        }

        frameBuf.resize(static_cast<size_t>(fw) * fh * 4);
        if (FAILED(conv->CopyPixels(nullptr, fw * 4, static_cast<UINT>(frameBuf.size()), frameBuf.data()))) {
            continue;
        }

        if (disposal == 3) {
            savedCanvas = canvas;
        }

        BlendRectPremul(canvas.data(), static_cast<int>(canvasW), static_cast<int>(canvasH),
                        frameBuf.data(), static_cast<int>(fw), static_cast<int>(fh),
                        static_cast<int>(left), static_cast<int>(top));

        DecodedBitmap db;
        db.width = static_cast<int>(canvasW);
        db.height = static_cast<int>(canvasH);
        db.pixels = canvas;
        int delayMs = static_cast<int>(delayCs) * 10;
        if (delayMs < 20) delayMs = 100; // GIF 規格上の 0/1cs は 100ms 相当
        db.delayMs = delayMs;
        img->frames.push_back(std::move(db));

        if (disposal == 2) {
            ClearRect(canvas.data(), static_cast<int>(canvasW), static_cast<int>(canvasH),
                      static_cast<int>(left), static_cast<int>(top), static_cast<int>(fw), static_cast<int>(fh));
        } else if (disposal == 3 && !savedCanvas.empty()) {
            canvas = savedCanvas;
        }
    }

    if (img->frames.empty()) {
        img->failed = true;
        img->error = L"GIF フレームをデコードできませんでした";
    }
    return img;
}

} // namespace

WicThreadContext::WicThreadContext() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) comInit_ = true;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory_));
}

WicThreadContext::~WicThreadContext() {
    factory_.Reset();
    if (comInit_) CoUninitialize();
}

namespace ImageDecoder {

std::wstring ExtractExtLower(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    size_t slash = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return L"";
    return ToLowerW(path.substr(dot));
}

bool IsSvgExtension(const std::wstring& extLower) {
    return extLower == L".svg";
}

bool IsGifExtension(const std::wstring& extLower) {
    return extLower == L".gif";
}

bool IsSupportedExtension(const std::wstring& extLower) {
    static constexpr const wchar_t* kExts[] = {
        L".jpg", L".jpeg", L".jpe", L".jfif",
        L".png",
        L".webp",
        L".avif",
        L".gif",
        L".svg",
        L".heic", L".heif",
        L".bmp", L".dib",
        L".ico",
        L".tif", L".tiff",
        L".jxr", L".wdp", L".hdp",
    };
    for (const wchar_t* e : kExts) {
        if (extLower == e) return true;
    }
    return false;
}

bool ReadImageDimensions(IWICImagingFactory* factory, const std::wstring& path,
                         int& outWidth, int& outHeight) {
    const std::wstring ext = ExtractExtLower(path);
    if (IsSvgExtension(ext)) {
        return ParseSvgDimensions(path, outWidth, outHeight);
    }
    if (!factory) return false;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        return false;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return false;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return false;

    const uint16_t ori = ReadExifOrientation(frame.Get());
    if (OrientationSwapsDims(ori)) {
        outWidth = static_cast<int>(h);
        outHeight = static_cast<int>(w);
    } else {
        outWidth = static_cast<int>(w);
        outHeight = static_cast<int>(h);
    }
    return true;
}

DecodedBitmapPtr DecodeThumbnail(IWICImagingFactory* factory, const std::wstring& path,
                                 int maxDim, int& outOrigW, int& outOrigH) {
    outOrigW = 0;
    outOrigH = 0;
    const std::wstring ext = ExtractExtLower(path);
    if (IsSvgExtension(ext)) {
        ParseSvgDimensions(path, outOrigW, outOrigH);
        return nullptr;
    }
    if (!factory) return nullptr;

    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &decoder)) || !decoder) {
        return nullptr;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) return nullptr;

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) return nullptr;

    const uint16_t ori = ReadExifOrientation(frame.Get());
    const bool swap = OrientationSwapsDims(ori);
    outOrigW = static_cast<int>(swap ? h : w);
    outOrigH = static_cast<int>(swap ? w : h);

    // まず元フレーム上で縮小する（巨大画像での高速化）
    ComPtr<IWICBitmapSource> src = frame;
    const int longEdge = static_cast<int>(std::max(w, h));
    if (longEdge > maxDim && maxDim > 0) {
        const double scale = static_cast<double>(maxDim) / static_cast<double>(longEdge);
        const UINT tw = std::max<UINT>(1, static_cast<UINT>(std::lround(w * scale)));
        const UINT th = std::max<UINT>(1, static_cast<UINT>(std::lround(h * scale)));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(src.Get(), tw, th, WICBitmapInterpolationModeFant))) {
            src = scaler;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(&conv))) return nullptr;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }

    UINT outW = 0, outH = 0;
    if (FAILED(conv->GetSize(&outW, &outH)) || outW == 0 || outH == 0) return nullptr;

    auto bmp = std::make_shared<DecodedBitmap>();
    bmp->width = static_cast<int>(outW);
    bmp->height = static_cast<int>(outH);
    bmp->pixels.resize(static_cast<size_t>(outW) * outH * 4);
    if (FAILED(conv->CopyPixels(nullptr, outW * 4, static_cast<UINT>(bmp->pixels.size()), bmp->pixels.data()))) {
        return nullptr;
    }
    if (ori > 1) {
        ApplyExifOrientationInMemory(bmp->pixels, bmp->width, bmp->height, ori);
    }
    return bmp;
}

DecodedImagePtr DecodeFullImage(IWICImagingFactory* factory, const std::wstring& path,
                                int maxTextureDim) {
    auto img = std::make_shared<DecodedImage>();
    const std::wstring ext = ExtractExtLower(path);

    if (IsSvgExtension(ext)) {
        img->isSvg = true;
        if (!ReadFileAllBytes(path, img->svgBytes, 32ULL * 1024 * 1024)) {
            img->failed = true;
            img->error = L"SVG ファイルを読み込めませんでした";
            return img;
        }
        ParseSvgDimensions(path, img->width, img->height);
        return img;
    }

    if (!factory) {
        img->failed = true;
        img->error = L"WIC 初期化に失敗しました";
        return img;
    }

    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = E_FAIL;
    // 64MB 以下のファイルは 1 回のシーケンシャル読込でメモリへ吸い上げてからデコード
    // （共有違反・ファイルロック防止＋HDD/ネットワークドライブでのランダムシーク回避）
    std::vector<uint8_t> fileBytes;
    ComPtr<IStream> memStream;
    if (ReadFileAllBytes(path, fileBytes, 64ULL * 1024 * 1024) && !fileBytes.empty()) {
        memStream.Attach(SHCreateMemStream(fileBytes.data(), static_cast<UINT>(fileBytes.size())));
        if (memStream) {
            hr = factory->CreateDecoderFromStream(memStream.Get(), nullptr,
                                                  WICDecodeMetadataCacheOnDemand, &decoder);
        }
    }
    if (FAILED(hr) || !decoder) {
        hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnDemand, &decoder);
    }
    if (FAILED(hr) || !decoder) {
        img->failed = true;
        if (ext == L".webp" || ext == L".avif" || ext == L".heic" || ext == L".heif") {
            img->error = L"この形式の Windows 画像拡張コーデックが利用できません (" + ext + L")";
        } else {
            img->error = L"画像をデコードできませんでした";
        }
        return img;
    }

    // アニメーション GIF 判定
    if (IsGifExtension(ext)) {
        UINT count = 0;
        if (SUCCEEDED(decoder->GetFrameCount(&count)) && count > 1) {
            return DecodeAnimatedGif(factory, decoder.Get(), count);
        }
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame)) || !frame) {
        img->failed = true;
        img->error = L"画像フレームを取得できませんでした";
        return img;
    }

    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
        img->failed = true;
        img->error = L"画像サイズが取得できませんでした";
        return img;
    }

    const uint16_t ori = ReadExifOrientation(frame.Get());
    const bool swap = OrientationSwapsDims(ori);
    img->width = static_cast<int>(swap ? h : w);
    img->height = static_cast<int>(swap ? w : h);

    ComPtr<IWICBitmapSource> src = frame;
    // GPU テクスチャ上限を超える超高解像度画像のみ安全に縮小
    const int longEdge = static_cast<int>(std::max(w, h));
    if (maxTextureDim > 0 && longEdge > maxTextureDim) {
        const double scale = static_cast<double>(maxTextureDim) / static_cast<double>(longEdge);
        const UINT tw = std::max<UINT>(1, static_cast<UINT>(std::lround(w * scale)));
        const UINT th = std::max<UINT>(1, static_cast<UINT>(std::lround(h * scale)));
        ComPtr<IWICBitmapScaler> scaler;
        if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(src.Get(), tw, th, WICBitmapInterpolationModeHighQualityCubic))) {
            src = scaler;
        }
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        img->failed = true;
        img->error = L"ピクセル形式の変換に失敗しました";
        return img;
    }

    UINT outW = 0, outH = 0;
    if (FAILED(conv->GetSize(&outW, &outH)) || outW == 0 || outH == 0) {
        img->failed = true;
        img->error = L"変換後のサイズが無効です";
        return img;
    }

    DecodedBitmap db;
    db.width = static_cast<int>(outW);
    db.height = static_cast<int>(outH);
    db.pixels.resize(static_cast<size_t>(outW) * outH * 4);
    if (FAILED(conv->CopyPixels(nullptr, outW * 4, static_cast<UINT>(db.pixels.size()), db.pixels.data()))) {
        img->failed = true;
        img->error = L"ピクセルの読み取りに失敗しました";
        return img;
    }
    if (ori > 1) {
        ApplyExifOrientationInMemory(db.pixels, db.width, db.height, ori);
    }
    img->frames.push_back(std::move(db));
    return img;
}

namespace {

std::wstring TrimWide(std::wstring s) {
    while (!s.empty() && (s.back() == L'\0' || iswspace(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && iswspace(s[i])) ++i;
    if (i > 0) s.erase(0, i);
    return s;
}

std::wstring FormatFileTimeLocal(uint64_t ft64) {
    if (ft64 == 0) return L"";
    FILETIME ft{};
    ft.dwLowDateTime = static_cast<DWORD>(ft64 & 0xFFFFFFFFULL);
    ft.dwHighDateTime = static_cast<DWORD>(ft64 >> 32);
    FILETIME local{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st)) return L"";
    wchar_t buf[64];
    swprintf_s(buf, L"%04u/%02u/%02u %02u:%02u:%02u",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring FormatExifDateString(std::wstring s) {
    s = TrimWide(std::move(s));
    // "YYYY:MM:DD HH:MM:SS" -> "YYYY/MM/DD HH:MM:SS"
    if (s.size() >= 10 && s[4] == L':' && s[7] == L':') {
        s[4] = L'/';
        s[7] = L'/';
    }
    return s;
}

bool QueryMetaString(IWICMetadataQueryReader* r, std::initializer_list<const wchar_t*> queries, std::wstring& out) {
    if (!r) return false;
    for (const wchar_t* q : queries) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(r->GetMetadataByName(q, &v))) {
            std::wstring res;
            if (v.vt == VT_LPWSTR && v.pwszVal) {
                res = v.pwszVal;
            } else if (v.vt == VT_BSTR && v.bstrVal) {
                res = v.bstrVal;
            } else if (v.vt == VT_LPSTR && v.pszVal) {
                const int need = MultiByteToWideChar(CP_UTF8, 0, v.pszVal, -1, nullptr, 0);
                if (need > 1) {
                    res.resize(static_cast<size_t>(need - 1));
                    MultiByteToWideChar(CP_UTF8, 0, v.pszVal, -1, res.data(), need);
                }
            } else if (v.vt == VT_FILETIME) {
                const uint64_t ft64 = (static_cast<uint64_t>(v.filetime.dwHighDateTime) << 32) | v.filetime.dwLowDateTime;
                res = FormatFileTimeLocal(ft64);
            }
            PropVariantClear(&v);
            res = TrimWide(std::move(res));
            if (!res.empty()) {
                out = std::move(res);
                return true;
            }
        } else {
            PropVariantClear(&v);
        }
    }
    return false;
}

bool QueryMetaDouble(IWICMetadataQueryReader* r, std::initializer_list<const wchar_t*> queries,
                     double& out, bool signedRat = false) {
    if (!r) return false;
    for (const wchar_t* q : queries) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(r->GetMetadataByName(q, &v))) {
            bool ok = false;
            double val = 0.0;
            if (v.vt == VT_R8) { val = v.dblVal; ok = true; }
            else if (v.vt == VT_R4) { val = v.fltVal; ok = true; }
            else if (v.vt == VT_UI2) { val = v.uiVal; ok = true; }
            else if (v.vt == VT_UI4) { val = v.ulVal; ok = true; }
            else if (v.vt == VT_I2) { val = v.iVal; ok = true; }
            else if (v.vt == VT_I4) { val = v.lVal; ok = true; }
            else if (v.vt == VT_UI8) {
                const uint32_t num = static_cast<uint32_t>(v.uhVal.QuadPart & 0xFFFFFFFFULL);
                const uint32_t den = static_cast<uint32_t>(v.uhVal.QuadPart >> 32);
                if (den != 0) { val = static_cast<double>(num) / static_cast<double>(den); ok = true; }
            } else if (v.vt == VT_I8) {
                if (signedRat) {
                    const int32_t num = static_cast<int32_t>(v.hVal.QuadPart & 0xFFFFFFFFLL);
                    const int32_t den = static_cast<int32_t>(v.hVal.QuadPart >> 32);
                    if (den != 0) { val = static_cast<double>(num) / static_cast<double>(den); ok = true; }
                } else {
                    const uint32_t num = static_cast<uint32_t>(v.uhVal.QuadPart & 0xFFFFFFFFULL);
                    const uint32_t den = static_cast<uint32_t>(v.uhVal.QuadPart >> 32);
                    if (den != 0) { val = static_cast<double>(num) / static_cast<double>(den); ok = true; }
                }
            }
            PropVariantClear(&v);
            if (ok && std::isfinite(val)) {
                out = val;
                return true;
            }
        } else {
            PropVariantClear(&v);
        }
    }
    return false;
}

bool QueryMetaInt(IWICMetadataQueryReader* r, std::initializer_list<const wchar_t*> queries, int& out) {
    if (!r) return false;
    for (const wchar_t* q : queries) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(r->GetMetadataByName(q, &v))) {
            bool ok = false;
            int val = 0;
            if (v.vt == VT_UI2) { val = v.uiVal; ok = true; }
            else if (v.vt == VT_UI4) { val = static_cast<int>(v.ulVal); ok = true; }
            else if (v.vt == VT_I2) { val = v.iVal; ok = true; }
            else if (v.vt == VT_I4) { val = v.lVal; ok = true; }
            else if (v.vt == (VT_VECTOR | VT_UI2) && v.caui.cElems > 0) { val = v.caui.pElems[0]; ok = true; }
            else if (v.vt == (VT_VECTOR | VT_UI4) && v.caul.cElems > 0) { val = static_cast<int>(v.caul.pElems[0]); ok = true; }
            PropVariantClear(&v);
            if (ok) {
                out = val;
                return true;
            }
        } else {
            PropVariantClear(&v);
        }
    }
    return false;
}

bool QueryGpsCoord(IWICMetadataQueryReader* r,
                   std::initializer_list<const wchar_t*> valQueries,
                   std::initializer_list<const wchar_t*> refQueries,
                   double& outDeg) {
    if (!r) return false;
    bool gotVal = false;
    double deg = 0.0;
    for (const wchar_t* q : valQueries) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(r->GetMetadataByName(q, &v))) {
            if (v.vt == (VT_VECTOR | VT_UI8) && v.cauh.cElems >= 3) {
                auto rat = [](ULARGE_INTEGER u) -> double {
                    const uint32_t num = static_cast<uint32_t>(u.QuadPart & 0xFFFFFFFFULL);
                    const uint32_t den = static_cast<uint32_t>(u.QuadPart >> 32);
                    return den ? (static_cast<double>(num) / static_cast<double>(den)) : 0.0;
                };
                deg = rat(v.cauh.pElems[0]) + rat(v.cauh.pElems[1]) / 60.0 + rat(v.cauh.pElems[2]) / 3600.0;
                gotVal = true;
            } else if (v.vt == (VT_VECTOR | VT_R8) && v.cadbl.cElems >= 3) {
                deg = v.cadbl.pElems[0] + v.cadbl.pElems[1] / 60.0 + v.cadbl.pElems[2] / 3600.0;
                gotVal = true;
            }
            PropVariantClear(&v);
            if (gotVal) break;
        } else {
            PropVariantClear(&v);
        }
    }
    if (!gotVal) return false;
    std::wstring ref;
    if (QueryMetaString(r, refQueries, ref) && !ref.empty()) {
        if (ref[0] == L'S' || ref[0] == L's' || ref[0] == L'W' || ref[0] == L'w') deg = -deg;
    }
    outDeg = deg;
    return true;
}

std::wstring FormatNumberClean(double v, int maxDecimals) {
    wchar_t fmt[16], buf[64];
    swprintf_s(fmt, L"%%.%df", maxDecimals);
    swprintf_s(buf, fmt, v);
    std::wstring s = buf;
    if (s.find(L'.') != std::wstring::npos) {
        while (!s.empty() && s.back() == L'0') s.pop_back();
        if (!s.empty() && s.back() == L'.') s.pop_back();
    }
    return s;
}

const wchar_t* OrientationText(int ori) {
    switch (ori) {
    case 1: return L"標準 (1)";
    case 2: return L"左右反転 (2)";
    case 3: return L"180° 回転 (3)";
    case 4: return L"上下反転 (4)";
    case 5: return L"左右反転 + 左 90° (5)";
    case 6: return L"右 90° 回転 (6)";
    case 7: return L"左右反転 + 右 90° (7)";
    case 8: return L"左 90° 回転 (8)";
    default: return L"";
    }
}

} // namespace

ExifInfo ReadExifInfo(IWICImagingFactory* factory, const ImageEntry& entry) {
    ExifInfo info;
    info.cacheKey = entry.cacheKey;
    info.path = entry.path;

    // 1. 基本ファイル情報
    info.fileRows.push_back({L"ファイル名", entry.name});
    std::wstring fmt = entry.ext.size() > 1 ? entry.ext.substr(1) : L"";
    if (!fmt.empty()) CharUpperBuffW(fmt.data(), static_cast<DWORD>(fmt.size()));

    int w = entry.dimsKnown ? entry.width : 0;
    int h = entry.dimsKnown ? entry.height : 0;
    UINT frameCount = 1;
    uint16_t ori = 1;

    ComPtr<IWICMetadataQueryReader> reader;
    if (!entry.isSvg && factory) {
        ComPtr<IWICBitmapDecoder> decoder;
        if (SUCCEEDED(factory->CreateDecoderFromFilename(entry.path.c_str(), nullptr, GENERIC_READ,
                                                         WICDecodeMetadataCacheOnDemand, &decoder)) && decoder) {
            decoder->GetFrameCount(&frameCount);
            ComPtr<IWICBitmapFrameDecode> frame;
            if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                ori = ReadExifOrientation(frame.Get());
                if (w <= 0 || h <= 0) {
                    UINT fw = 0, fh = 0;
                    if (SUCCEEDED(frame->GetSize(&fw, &fh)) && fw > 0 && fh > 0) {
                        const bool swap = OrientationSwapsDims(ori);
                        w = static_cast<int>(swap ? fh : fw);
                        h = static_cast<int>(swap ? fw : fh);
                    }
                }
                frame->GetMetadataQueryReader(&reader);
            }
        }
    } else if (entry.isSvg && (w <= 0 || h <= 0)) {
        ParseSvgDimensions(entry.path, w, h);
    }

    if (!fmt.empty()) {
        if (frameCount > 1) fmt += L" (" + std::to_wstring(frameCount) + L" フレーム)";
        info.fileRows.push_back({L"形式", fmt});
    }
    if (w > 0 && h > 0) {
        wchar_t rb[96];
        const double mp = (static_cast<double>(w) * h) / 1000000.0;
        if (mp >= 0.1) swprintf_s(rb, L"%d × %d px (%.1f MP)", w, h, mp);
        else swprintf_s(rb, L"%d × %d px", w, h);
        info.fileRows.push_back({L"解像度", rb});
    }
    info.fileRows.push_back({L"サイズ", FormatFileSize(entry.fileSize)});
    if (entry.mtime != 0) {
        std::wstring mt = FormatFileTimeLocal(entry.mtime);
        if (!mt.empty()) info.fileRows.push_back({L"更新日時", mt});
    }

    // 2. EXIF 撮影情報
    if (reader) {
        std::wstring dt;
        if (QueryMetaString(reader.Get(), {
                L"/app1/ifd/exif/{ushort=36867}",
                L"/ifd/exif/{ushort=36867}",
                L"System.Photo.DateTaken",
                L"/app1/ifd/{ushort=306}",
                L"/ifd/{ushort=306}"
            }, dt)) {
            info.cameraRows.push_back({L"撮影日時", FormatExifDateString(dt)});
        }

        std::wstring make, model;
        QueryMetaString(reader.Get(), {L"System.Photo.CameraManufacturer", L"/app1/ifd/{ushort=271}", L"/ifd/{ushort=271}"}, make);
        QueryMetaString(reader.Get(), {L"System.Photo.CameraModel", L"/app1/ifd/{ushort=272}", L"/ifd/{ushort=272}"}, model);
        if (!make.empty() || !model.empty()) {
            std::wstring cam;
            if (!model.empty() && !make.empty()) {
                const std::wstring mLow = ToLowerW(model);
                const std::wstring mkLow = ToLowerW(make);
                const size_t sp = mkLow.find(L' ');
                const std::wstring mkFirst = (sp != std::wstring::npos) ? mkLow.substr(0, sp) : mkLow;
                cam = (mLow.find(mkFirst) != std::wstring::npos) ? model : (make + L" " + model);
            } else {
                cam = !model.empty() ? model : make;
            }
            info.cameraRows.push_back({L"カメラ", cam});
        }

        std::wstring lens;
        if (QueryMetaString(reader.Get(), {
                L"System.Photo.LensModel",
                L"/app1/ifd/exif/{ushort=42036}",
                L"/ifd/exif/{ushort=42036}"
            }, lens)) {
            info.cameraRows.push_back({L"レンズ", lens});
        }

        double focal = 0.0;
        int focal35 = 0;
        const bool hasFocal = QueryMetaDouble(reader.Get(), {
            L"System.Photo.FocalLength", L"/app1/ifd/exif/{ushort=37386}", L"/ifd/exif/{ushort=37386}"
        }, focal);
        const bool hasFocal35 = QueryMetaInt(reader.Get(), {
            L"System.Photo.FocalLengthInFilm", L"/app1/ifd/exif/{ushort=41989}", L"/ifd/exif/{ushort=41989}"
        }, focal35) && focal35 > 0;
        if (hasFocal && focal > 0.0) {
            std::wstring fl = FormatNumberClean(focal, 1) + L" mm";
            if (hasFocal35 && std::abs(focal35 - static_cast<int>(std::lround(focal))) > 1) {
                fl += L" (35mm換算 " + std::to_wstring(focal35) + L" mm)";
            }
            info.cameraRows.push_back({L"焦点距離", fl});
        } else if (hasFocal35) {
            info.cameraRows.push_back({L"焦点距離", std::to_wstring(focal35) + L" mm (35mm換算)"});
        }

        double fnum = 0.0;
        if (QueryMetaDouble(reader.Get(), {
                L"System.Photo.FNumber", L"/app1/ifd/exif/{ushort=33437}", L"/ifd/exif/{ushort=33437}"
            }, fnum) && fnum > 0.0) {
            info.cameraRows.push_back({L"F値", L"f/" + FormatNumberClean(fnum, 1)});
        }

        double expTime = 0.0;
        if (QueryMetaDouble(reader.Get(), {
                L"System.Photo.ExposureTime", L"/app1/ifd/exif/{ushort=33434}", L"/ifd/exif/{ushort=33434}"
            }, expTime) && expTime > 0.0) {
            std::wstring ss;
            if (expTime < 0.5) {
                const int inv = std::max(1, static_cast<int>(std::lround(1.0 / expTime)));
                ss = L"1/" + std::to_wstring(inv) + L" 秒";
            } else {
                ss = FormatNumberClean(expTime, 2) + L" 秒";
            }
            info.cameraRows.push_back({L"シャッター", ss});
        }

        int iso = 0;
        if (QueryMetaInt(reader.Get(), {
                L"System.Photo.ISOSpeed", L"/app1/ifd/exif/{ushort=34855}", L"/ifd/exif/{ushort=34855}"
            }, iso) && iso > 0) {
            info.cameraRows.push_back({L"ISO", L"ISO " + std::to_wstring(iso)});
        }

        double expBias = 0.0;
        if (QueryMetaDouble(reader.Get(), {
                L"System.Photo.ExposureBias", L"/app1/ifd/exif/{ushort=37380}", L"/ifd/exif/{ushort=37380}"
            }, expBias, true)) {
            std::wstring eb;
            if (std::fabs(expBias) < 0.01) eb = L"0 EV";
            else eb = (expBias > 0 ? L"+" : L"") + FormatNumberClean(expBias, 2) + L" EV";
            info.cameraRows.push_back({L"露出補正", eb});
        }

        int expProg = 0;
        if (QueryMetaInt(reader.Get(), {
                L"System.Photo.ExposureProgram", L"/app1/ifd/exif/{ushort=34850}", L"/ifd/exif/{ushort=34850}"
            }, expProg) && expProg > 0) {
            const wchar_t* pName = nullptr;
            switch (expProg) {
            case 1: pName = L"マニュアル (M)"; break;
            case 2: pName = L"プログラム AE (P)"; break;
            case 3: pName = L"絞り優先 (Av)"; break;
            case 4: pName = L"シャッター優先 (Tv)"; break;
            case 5: pName = L"クリエイティブ"; break;
            case 6: pName = L"アクション"; break;
            case 7: pName = L"ポートレート"; break;
            case 8: pName = L"風景"; break;
            }
            if (pName) info.cameraRows.push_back({L"露出モード", pName});
        }

        int wb = -1;
        if (QueryMetaInt(reader.Get(), {
                L"System.Photo.WhiteBalance", L"/app1/ifd/exif/{ushort=41987}", L"/ifd/exif/{ushort=41987}"
            }, wb) && (wb == 0 || wb == 1)) {
            info.cameraRows.push_back({L"ホワイトバランス", wb == 0 ? L"オート" : L"マニュアル"});
        }

        int flash = -1;
        if (QueryMetaInt(reader.Get(), {
                L"System.Photo.Flash", L"/app1/ifd/exif/{ushort=37385}", L"/ifd/exif/{ushort=37385}"
            }, flash) && flash >= 0) {
            info.cameraRows.push_back({L"フラッシュ", (flash & 1) ? L"発光" : L"非発光"});
        }

        int meter = 0;
        if (QueryMetaInt(reader.Get(), {
                L"System.Photo.MeteringMode", L"/app1/ifd/exif/{ushort=37383}", L"/ifd/exif/{ushort=37383}"
            }, meter) && meter > 0) {
            const wchar_t* mName = nullptr;
            switch (meter) {
            case 1: mName = L"平均"; break;
            case 2: mName = L"中央重点"; break;
            case 3: mName = L"スポット"; break;
            case 4: mName = L"マルチスポット"; break;
            case 5: mName = L"マルチパターン"; break;
            case 6: mName = L"部分測光"; break;
            }
            if (mName) info.cameraRows.push_back({L"測光モード", mName});
        }

        int cs = 0;
        if (QueryMetaInt(reader.Get(), {L"/app1/ifd/exif/{ushort=40961}", L"/ifd/exif/{ushort=40961}"}, cs)) {
            if (cs == 1) info.cameraRows.push_back({L"色空間", L"sRGB"});
            else if (cs == 65535) info.cameraRows.push_back({L"色空間", L"Uncalibrated"});
        }

        if (ori > 1) {
            info.cameraRows.push_back({L"EXIF 向き", OrientationText(ori)});
        }

        std::wstring sw;
        if (QueryMetaString(reader.Get(), {L"System.ApplicationName", L"/app1/ifd/{ushort=305}", L"/ifd/{ushort=305}"}, sw)) {
            info.cameraRows.push_back({L"ソフト", sw});
        }

        double lat = 0.0, lon = 0.0;
        if (QueryGpsCoord(reader.Get(),
                          {L"/app1/ifd/gps/{ushort=2}", L"/ifd/gps/{ushort=2}"},
                          {L"/app1/ifd/gps/{ushort=1}", L"/ifd/gps/{ushort=1}"}, lat) &&
            QueryGpsCoord(reader.Get(),
                          {L"/app1/ifd/gps/{ushort=4}", L"/ifd/gps/{ushort=4}"},
                          {L"/app1/ifd/gps/{ushort=3}", L"/ifd/gps/{ushort=3}"}, lon)) {
            wchar_t gb[96];
            swprintf_s(gb, L"%.6f, %.6f", lat, lon);
            info.cameraRows.push_back({L"GPS", gb});
        }

        info.hasExif = !info.cameraRows.empty();
    }

    // コピー用サマリ文字列
    for (const auto& r : info.fileRows) {
        info.summaryText += r.label + L": " + r.value + L"\r\n";
    }
    if (!info.cameraRows.empty()) {
        info.summaryText += L"\r\n[EXIF]\r\n";
        for (const auto& r : info.cameraRows) {
            info.summaryText += r.label + L": " + r.value + L"\r\n";
        }
    }
    return info;
}

} // namespace ImageDecoder
