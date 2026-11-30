/*
Copyright 2017-2022 Google Inc. All Rights Reserved.

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS-IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
*/

#include "redux/tools/texture_pipeline/generate_mipmaps.h"

#include <vector>
#include "redux/modules/base/logging.h"
#include "redux/modules/graphics/image_utils.h"

namespace redux::tool {

static int UvAndChannelToIndex(const ImageData& image, int u, int v, int c) {
  const int channel_count = GetChannelCountForFormat(image.GetFormat());
  return (v * image.GetSize().x + u) * channel_count + c;
}

std::vector<ImageData> GenerateMipmaps(ImageData image) {
  return GenerateMipmaps(std::move(image), GenerateMipmapsOptions{});
}

std::vector<ImageData> GenerateMipmaps(ImageData image,
                                       const GenerateMipmapsOptions& options) {
  const ImageFormat format = image.GetFormat();
  const int chan_count = GetChannelCountForFormat(format);
  CHECK_NE(chan_count, 0) << "Unsupported format";

  int bits_per_channel = GetBitsPerPixel(format) / chan_count;
  CHECK_EQ(bits_per_channel, 8)  << "Only 8 bit images are supported";

  std::vector<ImageData> images;
  images.push_back(std::move(image));

  while (images.back().GetSize().x > 1 && images.back().GetSize().y > 1) {
    ImageData src = images.back().Clone();
    const vec2i src_size = src.GetSize();
    const vec2i dst_size = src_size / 2;
    const size_t dst_data_size = CalculateDataSize(format, dst_size);

    DataContainer dst_data = DataContainer::Allocate(dst_data_size);
    ImageData dst = ImageData(format, dst_size, std::move(dst_data));
    uint8_t* src_bytes = const_cast<uint8_t*>(
        reinterpret_cast<const uint8_t*>(src.GetData()));
    uint8_t* dst_bytes =
        const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(dst.GetData()));

    // If the source has premultiplied alpha, unpremultiply before filtering
    // to avoid dark fringes at transparent edges.
    if (options.premultiplied_alpha && chan_count == 4) {
      UnpremultiplyAlpha(src_bytes, src_size);
    }

    // If the source is sRGB-encoded, convert RGB channels to linear space
    // so that filtering operates in the correct (perceptually uniform) domain.
    if (options.srgb) {
      ConvertSrgbToLinear(src_bytes, src_size, chan_count);
    }

    for (int yy = 0; yy < dst_size.y; ++yy) {
      for (int xx = 0; xx < dst_size.x; ++xx) {
        for (int cc = 0; cc < chan_count; ++cc) {
          // Simple box filter, and this does not correctly account for non-
          // power-of-two textures, but instead behaves as nearest-neighbor.  A
          // better implementation of box would use bilinear interpolation to
          // help with pixel siting in non-POT cases.
          const int xx2 = xx * 2, yy2 = yy * 2;
          const int p00 = UvAndChannelToIndex(src, xx2 + 0, yy2 + 0, cc);
          const int p01 = UvAndChannelToIndex(src, xx2 + 1, yy2 + 0, cc);
          const int p10 = UvAndChannelToIndex(src, xx2 + 0, yy2 + 1, cc);
          const int p11 = UvAndChannelToIndex(src, xx2 + 1, yy2 + 1, cc);
          const int total = static_cast<int>(src_bytes[p00]) +
                            static_cast<int>(src_bytes[p10]) +
                            static_cast<int>(src_bytes[p01]) +
                            static_cast<int>(src_bytes[p11]);
          dst_bytes[UvAndChannelToIndex(dst, xx, yy, cc)] =
              static_cast<std::byte>(total / 4);
        }
      }
    }

    // If we converted to linear, convert the *result* back to sRGB.
    if (options.srgb) {
      ConvertLinearToSrgb(dst_bytes, dst_size, chan_count);
    }

    // If the source had premultiplied alpha, re-premultiply the filtered
    // result so that downstream consumers get consistent data.
    if (options.premultiplied_alpha && chan_count == 4) {
      PremultiplyAlpha(dst_bytes, dst_size);
    }

    images.push_back(std::move(dst));
  }

  return images;
}

}  // namespace redux::tool
