/*
Copyright 2017-2019 Google Inc. All Rights Reserved.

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

#include "lullaby/tools/texture_pipeline/mipmap_generator.h"

#include <algorithm>
#include <cmath>
#include <vector>
#include "lullaby/modules/render/image_data.h"
#include "lullaby/util/logging.h"

namespace lull {
namespace tool {

namespace {

float SrgbByteToLinear(uint8_t srgb_byte) {
  const float c = srgb_byte / 255.0f;
  if (c <= 0.04045f) {
    return c / 12.92f;
  }
  return std::pow((c + 0.055f) / 1.055f, 2.4f);
}

uint8_t LinearToSrgbByte(float linear) {
  float c;
  if (linear <= 0.0031308f) {
    c = 12.92f * linear;
  } else {
    c = 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
  }
  if (c < 0.0f) c = 0.0f;
  if (c > 1.0f) c = 1.0f;
  return static_cast<uint8_t>(c * 255.0f + 0.5f);
}

void ConvertSrgbRgbToLinear(uint8_t* data, const mathfu::vec2i& size,
                            int channels) {
  const int num_pixels = size.x * size.y;
  for (int i = 0; i < num_pixels; ++i) {
    for (int c = 0; c < 3 && c < channels; ++c) {
      const float linear = SrgbByteToLinear(data[i * channels + c]);
      data[i * channels + c] =
          static_cast<uint8_t>(linear * 255.0f + 0.5f);
    }
  }
}

void ConvertLinearRgbToSrgb(uint8_t* data, const mathfu::vec2i& size,
                            int channels) {
  const int num_pixels = size.x * size.y;
  for (int i = 0; i < num_pixels; ++i) {
    for (int c = 0; c < 3 && c < channels; ++c) {
      data[i * channels + c] =
          LinearToSrgbByte(data[i * channels + c] / 255.0f);
    }
  }
}

void UnpremultiplyAlpha(uint8_t* data, const mathfu::vec2i& size) {
  const int num_pixels = size.x * size.y;
  for (int i = 0; i < num_pixels; ++i) {
    uint8_t* pixel = data + i * 4;
    const uint8_t alpha = pixel[3];
    if (alpha > 0 && alpha < 255) {
      pixel[0] = static_cast<uint8_t>(
          std::min(255, (static_cast<int>(pixel[0]) * 255) / alpha));
      pixel[1] = static_cast<uint8_t>(
          std::min(255, (static_cast<int>(pixel[1]) * 255) / alpha));
      pixel[2] = static_cast<uint8_t>(
          std::min(255, (static_cast<int>(pixel[2]) * 255) / alpha));
    }
  }
}

void PremultiplyAlpha(uint8_t* data, const mathfu::vec2i& size) {
  const int num_pixels = size.x * size.y;
  for (int i = 0; i < num_pixels; ++i) {
    uint8_t* pixel = data + i * 4;
    const auto alpha = static_cast<uint16_t>(pixel[3]);
    pixel[0] =
        static_cast<uint8_t>((static_cast<uint16_t>(pixel[0]) * alpha) / 255);
    pixel[1] =
        static_cast<uint8_t>((static_cast<uint16_t>(pixel[1]) * alpha) / 255);
    pixel[2] =
        static_cast<uint8_t>((static_cast<uint16_t>(pixel[2]) * alpha) / 255);
  }
}

}  // namespace

int UvAndChannelToIndex(const ImageData& image, int u, int v, int c) {
  const int channel_count = ImageData::GetChannelCount(image.GetFormat());
  return (v * image.GetSize().x + u) * channel_count + c;
}

std::vector<ImageData> GenerateMipmapLevels(ImageData image) {
  return GenerateMipmapLevels(std::move(image), MipmapOptions{});
}

std::vector<ImageData> GenerateMipmapLevels(ImageData image,
                                            const MipmapOptions& options) {
  const ImageData::Format format = image.GetFormat();
  const int chan_count = ImageData::GetChannelCount(format);
  if (chan_count == 0) {
    LOG(ERROR) << "Unsupported format";
    return {};
  }
  int bits_per_channel = ImageData::GetBitsPerPixel(format) / chan_count;
  if (bits_per_channel != 8) {
    LOG(ERROR) << "Only 8 bit images are supported";
    return {};
  }

  std::vector<ImageData> images;
  images.push_back(std::move(image));

  while (images.back().GetSize().x > 1 && images.back().GetSize().y > 1) {
    ImageData src = images.back().CreateHeapCopy();
    const mathfu::vec2i src_size = src.GetSize();
    const mathfu::vec2i dst_size = src_size / 2;
    const size_t dst_data_size =
        ImageData::CalculateDataSize(format, dst_size);
    DataContainer dst_data =
        DataContainer::CreateHeapDataContainer(dst_data_size);
    ImageData dst = ImageData(format, dst_size, std::move(dst_data));
    uint8_t* src_bytes = src.GetMutableBytes();
    uint8_t* dst_bytes = dst.GetMutableBytes();

    // If the source has premultiplied alpha, unpremultiply before filtering
    // to avoid dark fringes at transparent edges.
    if (options.premultiplied_alpha && chan_count == 4) {
      UnpremultiplyAlpha(src_bytes, src_size);
    }

    // If the source is sRGB-encoded, convert RGB channels to linear space
    // so that filtering operates in the correct domain.
    if (options.srgb) {
      ConvertSrgbRgbToLinear(src_bytes, src_size, chan_count);
    }

    for (int yy = 0; yy < dst_size.y; ++yy) {
      for (int xx = 0; xx < dst_size.x; ++xx) {
        for (int cc = 0; cc < chan_count; ++cc) {
          const int xx2 = xx * 2, yy2 = yy * 2;
          const int p00 = UvAndChannelToIndex(src, xx2 + 0, yy2 + 0, cc);
          const int p01 = UvAndChannelToIndex(src, xx2 + 1, yy2 + 0, cc);
          const int p10 = UvAndChannelToIndex(src, xx2 + 0, yy2 + 1, cc);
          const int p11 = UvAndChannelToIndex(src, xx2 + 1, yy2 + 1, cc);
          const int total =
              src_bytes[p00] + src_bytes[p10] + src_bytes[p01] + src_bytes[p11];
          dst_bytes[UvAndChannelToIndex(dst, xx, yy, cc)] = total / 4;
        }
      }
    }

    // Convert back to sRGB if needed.
    if (options.srgb) {
      ConvertLinearRgbToSrgb(dst_bytes, dst_size, chan_count);
    }

    // Re-premultiply if needed.
    if (options.premultiplied_alpha && chan_count == 4) {
      PremultiplyAlpha(dst_bytes, dst_size);
    }

    images.push_back(std::move(dst));
  }

  return images;
}

}  // namespace tool
}  // namespace lull
