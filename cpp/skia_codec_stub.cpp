// Skia 关闭 libpng 后的空实现补充（不改 Skia 源码）
//
// 背景：
//   为了不下载 chromium.googlesource.com 上的第三方依赖，Skia 是按
//   skia_use_libpng_*/skia_use_zlib=false 编的。但 Skia m130 有两处引用
//   没有宏保护，链接时必然报 LNK2019：
//
//     1. src/ports/SkScalerContext_win_dw.cpp :: generatePngMetrics()
//        -> SkPngDecoder::Decode        （官方没有提供“无解码器”空实现）
//     2. src/core/SkWriteBuffer.cpp :: serialize_image()
//        -> SkPngEncoder::Encode        （官方有 SkPngEncoder_none.cpp，
//                                         但那个文件只有开启
//                                         skia_use_no_png_encode 时才会编进去）
//
// 影响面：
//   只影响“PNG 位图字形”（COLR/CPAL v1 里的 CBDT/sbix 位图）与图像序列化。
//   本程序的界面全部是普通矢量文字，不依赖位图字形，因此退化为
//   “解码失败 → 走轮廓字形”是可接受的。
//
// 如果以后要真正支持 PNG（比如渲染彩色 emoji 字体），正确做法是给 Skia
// 补上 third_party/externals/libpng + zlib，然后打开
// skia_use_libpng_decode/encode 与 skia_use_zlib，并删除本文件。

#include "include/codec/SkPngDecoder.h"
#include "include/core/SkData.h"
#include "include/core/SkStream.h"
#include "include/encode/SkPngEncoder.h"

class GrDirectContext;
class SkImage;
class SkPixmap;
class SkWStream;

namespace SkPngEncoder {

bool Encode(SkWStream*, const SkPixmap&, const Options&) {
    return false;
}

sk_sp<SkData> Encode(GrDirectContext*, const SkImage*, const Options&) {
    return nullptr;
}

}  // namespace SkPngEncoder

namespace SkPngDecoder {

bool IsPng(const void*, size_t) {
    return false;
}

std::unique_ptr<SkCodec> Decode(std::unique_ptr<SkStream>, SkCodec::Result* result,
                                SkCodecs::DecodeContext) {
    if (result) *result = SkCodec::kUnimplemented;
    return nullptr;
}

std::unique_ptr<SkCodec> Decode(sk_sp<SkData>, SkCodec::Result* result,
                                SkCodecs::DecodeContext) {
    if (result) *result = SkCodec::kUnimplemented;
    return nullptr;
}

}  // namespace SkPngDecoder
