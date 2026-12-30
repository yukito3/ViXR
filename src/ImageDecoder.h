#pragma once

#include "Common.h"
#include <string>

// スレッドごとの COM + WIC ファクトリ管理
class WicThreadContext {
public:
    WicThreadContext();
    ~WicThreadContext();
    WicThreadContext(const WicThreadContext&) = delete;
    WicThreadContext& operator=(const WicThreadContext&) = delete;

    IWICImagingFactory* factory() const { return factory_.Get(); }

private:
    bool                       comInit_ = false;
    ComPtr<IWICImagingFactory> factory_;
};

namespace ImageDecoder {

// 対応拡張子判定（小文字拡張子 ".jpg" 等、またはフルパス）
bool IsSupportedExtension(const std::wstring& extLower);
bool IsSvgExtension(const std::wstring& extLower);
bool IsGifExtension(const std::wstring& extLower);
std::wstring ExtractExtLower(const std::wstring& path);

// ヘッダのみ読み取って実表示サイズ（EXIF回転反映済み）を取得（小画像フィルタ用）
bool ReadImageDimensions(IWICImagingFactory* factory, const std::wstring& path,
                         int& outWidth, int& outHeight);

// サムネイル用デコード（最大辺 maxDim に収まる 32bpp PBGRA を生成、EXIF回転反映済み）
// SVG はピクセル展開せず nullptr を返す（D2D SVG パスで描画）
DecodedBitmapPtr DecodeThumbnail(IWICImagingFactory* factory, const std::wstring& path,
                                 int maxDim, int& outOrigW, int& outOrigH);

// フル画像デコード（ビューア／先読み用。GIFアニメーション・EXIF回転・SVG読込対応）
DecodedImagePtr DecodeFullImage(IWICImagingFactory* factory, const std::wstring& path,
                                int maxTextureDim = 8192);

// EXIF・撮影情報＋ファイル詳細メタデータをヘッダから高速読み取り
ExifInfo ReadExifInfo(IWICImagingFactory* factory, const ImageEntry& entry);

} // namespace ImageDecoder
