/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

#include "DxtTexture.h"

#include "Application.h"
#include "ThreadPool.h"

#include <OgreBitwise.h>
#include <OgreRenderSystem.h>
#include <OgreRoot.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <functional>
#include <vector>

#define STB_DXT_IMPLEMENTATION
#define STB_DXT_STATIC
#include "stb_dxt.h"

using namespace Ogre;

namespace RoR {

namespace {

typedef std::vector<uint8> Bytes;

/// An uncompressed RGBA image
struct Picture
{
    Picture(uint32 w, uint32 h): width(w), height(h), rgba(size_t(w) * h * 4) {}

    uint8*       At(uint32 x, uint32 y)       { return &rgba[(size_t(y) * width + x) * 4]; }
    uint8 const* At(uint32 x, uint32 y) const { return &rgba[(size_t(y) * width + x) * 4]; }

    uint32 width;
    uint32 height;
    Bytes  rgba;
};

/// The start of a DDS file, including the magic number
struct DdsHeader
{
    static const size_t SIZE = 128;
    enum Offset { FLAGS = 8, HEIGHT = 12, WIDTH = 16, LINEAR_SIZE = 20, NUM_LEVELS = 28, FORMAT_FLAGS = 80, FOURCC = 84, CAPS = 108, CAPS2 = 112 };

    static const uint32 FLAG_NUM_LEVELS = 0x20000;
    static const uint32 FORMAT_FLAG_FOURCC = 0x4;
    static const uint32 CAPS_COMPLEX = 0x8;
    static const uint32 CAPS_MIPMAP = 0x400000;
    static const uint32 CAPS2_CUBEMAP = 0x200;
    static const uint32 CAPS2_VOLUME = 0x200000;

    uint32 Get(Offset offset) const       { uint32 value; std::memcpy(&value, bytes + offset, 4); return value; }
    void   Set(Offset offset, uint32 value) { std::memcpy(bytes + offset, &value, 4); }

    bool IsDxt() const
    {
        return std::memcmp(bytes, "DDS ", 4) == 0 && (this->Get(FORMAT_FLAGS) & FORMAT_FLAG_FOURCC) != 0
            && std::memcmp(bytes + FOURCC, "DXT", 3) == 0 && bytes[FOURCC + 3] >= '1' && bytes[FOURCC + 3] <= '5';
    }
    bool HasMipmaps() const { return (this->Get(CAPS) & CAPS_MIPMAP) != 0 && this->Get(NUM_LEVELS) > 1; } // Like OGRE's `DDSCodec`

    uint8 bytes[SIZE];
};

/// How one of the DXT formats stores a block of 4x4 texels
struct BlockFormat
{
    explicit BlockFormat(char number):
        has_cutout(number == '1'), has_explicit_alpha(number == '2' || number == '3'), size(has_cutout ? 8 : 16) {}

    size_t GetSize(uint32 width, uint32 height) const { return size_t((width + 3) / 4) * ((height + 3) / 4) * size; }

    bool   has_cutout;         //!< DXT1: no alpha channel, but texels can be transparent
    bool   has_explicit_alpha; //!< DXT2, DXT3: 4 bits per texel
    size_t size;
};

void Parallelize(uint32 count, std::function<void(uint32, uint32)> const& func)
{
    const uint32 MIN_PER_TASK = 16;
    const uint32 num_tasks = (App::GetThreadPool() != nullptr)
        ? Math::Clamp<uint32>(count / MIN_PER_TASK, 1, App::app_num_workers->getInt() + 1) : 1;
    std::vector<std::function<void()>> tasks;
    for (uint32 i = 0; i < num_tasks; i++)
    {
        const uint32 first = uint64(count) * i / num_tasks;
        const uint32 end = uint64(count) * (i + 1) / num_tasks;
        tasks.push_back([&func, first, end]() { func(first, end); });
    }
    if (num_tasks == 1)
    {
        tasks[0]();
    }
    else
    {
        App::GetThreadPool()->Parallelize(tasks);
    }
}

void UnpackColour(uint16 packed, uint8* rgb)
{
    const int r = packed >> 11, g = (packed >> 5) & 63, b = packed & 31;
    rgb[0] = static_cast<uint8>((r << 3) | (r >> 2));
    rgb[1] = static_cast<uint8>((g << 2) | (g >> 4));
    rgb[2] = static_cast<uint8>((b << 3) | (b >> 2));
}

uint16 PackColour(uint8 const* rgb)
{
    return static_cast<uint16>(((rgb[0] * 31 + 127) / 255) << 11 | ((rgb[1] * 63 + 127) / 255) << 5 | ((rgb[2] * 31 + 127) / 255));
}

/// @param rgba 4x4 texels
void DecodeBlock(BlockFormat const& format, uint8 const* block, uint8* rgba)
{
    uint8 const* colours = block + format.size - 8;
    uint16 ends[2];
    uint32 indices;
    std::memcpy(ends, colours, 4);
    std::memcpy(&indices, colours + 4, 4);

    uint8 palette[4][4] = {};
    UnpackColour(ends[0], palette[0]);
    UnpackColour(ends[1], palette[1]);
    const bool is_cutout = format.has_cutout && ends[0] <= ends[1];
    for (int c = 0; c < 3; c++)
    {
        palette[2][c] = static_cast<uint8>(is_cutout ? (palette[0][c] + palette[1][c]) / 2 : (2 * palette[0][c] + palette[1][c]) / 3);
        palette[3][c] = static_cast<uint8>(is_cutout ? 0 : (palette[0][c] + 2 * palette[1][c]) / 3);
    }
    for (int i = 0; i < 4; i++) { palette[i][3] = (is_cutout && i == 3) ? 0 : 255; }
    for (int i = 0; i < 16; i++) { std::memcpy(rgba + i * 4, palette[(indices >> (2 * i)) & 3], 4); }

    if (format.has_cutout)
        return;

    uint64 bits;
    std::memcpy(&bits, block, 8);
    if (format.has_explicit_alpha)
    {
        for (int i = 0; i < 16; i++) { rgba[i * 4 + 3] = static_cast<uint8>(((bits >> (4 * i)) & 15) * 17); }
        return;
    }
    int alphas[8] = { block[0], block[1], 0, 0, 0, 0, 0, 255 };
    const int num_steps = (alphas[0] > alphas[1]) ? 7 : 5;
    for (int i = 1; i < num_steps; i++) { alphas[i + 1] = ((num_steps - i) * alphas[0] + i * alphas[1]) / num_steps; }
    for (int i = 0; i < 16; i++) { rgba[i * 4 + 3] = static_cast<uint8>(alphas[(bits >> (16 + 3 * i)) & 7]); }
}

/// DXT1 with transparent texels, which `stb_dxt` can't do: two colours, their average and transparent
void EncodeCutoutBlock(uint8 const* rgba, uint8* block)
{
    // The colours are the two opaque texels which differ most in brightness
    int darkest = -1, brightest = -1;
    auto get_brightness = [rgba](int i) { return 2 * rgba[i * 4] + 5 * rgba[i * 4 + 1] + rgba[i * 4 + 2]; };
    for (int i = 0; i < 16; i++)
    {
        if (rgba[i * 4 + 3] < 128)
            continue;
        if (darkest < 0 || get_brightness(i) < get_brightness(darkest)) { darkest = i; }
        if (brightest < 0 || get_brightness(i) > get_brightness(brightest)) { brightest = i; }
    }
    uint16 ends[2] = { 0, 0 };
    if (darkest >= 0)
    {
        ends[0] = PackColour(rgba + darkest * 4);
        ends[1] = PackColour(rgba + brightest * 4);
        if (ends[0] > ends[1]) { std::swap(ends[0], ends[1]); } // This order marks a block with transparent texels
    }
    uint8 palette[3][3];
    UnpackColour(ends[0], palette[0]);
    UnpackColour(ends[1], palette[1]);
    for (int c = 0; c < 3; c++) { palette[2][c] = static_cast<uint8>((palette[0][c] + palette[1][c]) / 2); }

    uint32 indices = 0;
    for (int i = 0; i < 16; i++)
    {
        uint32 best = 3;
        int best_error = INT_MAX;
        for (uint32 p = 0; p < 3 && rgba[i * 4 + 3] >= 128; p++)
        {
            int error = 0;
            for (int c = 0; c < 3; c++) { error += Math::Sqr(rgba[i * 4 + c] - palette[p][c]); }
            if (error < best_error) { best = p; best_error = error; }
        }
        indices |= best << (2 * i);
    }
    std::memcpy(block, ends, 4);
    std::memcpy(block + 4, &indices, 4);
}

/// @param rgba 4x4 texels
void EncodeBlock(BlockFormat const& format, uint8 const* rgba, uint8* block)
{
    uint8 alphas[16];
    uint8 opaque[16 * 4];
    std::memcpy(opaque, rgba, sizeof(opaque));
    bool has_transparent = false;
    for (int i = 0; i < 16; i++)
    {
        alphas[i] = rgba[i * 4 + 3];
        opaque[i * 4 + 3] = 255;
        has_transparent = has_transparent || alphas[i] < 128;
    }

    if (format.has_cutout && has_transparent)
    {
        EncodeCutoutBlock(rgba, block);
        return;
    }
    stb_compress_dxt_block(block + format.size - 8, opaque, 0, STB_DXT_NORMAL);
    if (format.has_explicit_alpha)
    {
        uint64 bits = 0;
        for (int i = 0; i < 16; i++) { bits |= uint64((alphas[i] * 15 + 127) / 255) << (4 * i); }
        std::memcpy(block, &bits, 8);
    }
    else if (!format.has_cutout)
    {
        stb_compress_bc4_block(block, alphas);
    }
}

Picture Decode(BlockFormat const& format, uint8 const* blocks, uint32 width, uint32 height)
{
    Picture picture(width, height);
    const uint32 blocks_per_row = (width + 3) / 4;
    Parallelize((height + 3) / 4, [&](uint32 first_row, uint32 end_row)
    {
        uint8 texels[16 * 4];
        for (uint32 row = first_row; row < end_row; row++)
        {
            for (uint32 column = 0; column < blocks_per_row; column++)
            {
                DecodeBlock(format, blocks + (size_t(row) * blocks_per_row + column) * format.size, texels);
                const uint32 num_x = std::min(4u, width - column * 4);
                const uint32 num_y = std::min(4u, height - row * 4);
                for (uint32 y = 0; y < num_y; y++) { std::memcpy(picture.At(column * 4, row * 4 + y), texels + y * 16, num_x * 4); }
            }
        }
    });
    return picture;
}

/// @param encode_block Gets 4x4 RGBA texels and where to write the block
void Encode(size_t block_size, std::function<void(uint8 const*, uint8*)> const& encode_block, Picture const& picture, Bytes& out)
{
    const size_t start = out.size();
    out.resize(start + size_t((picture.width + 3) / 4) * ((picture.height + 3) / 4) * block_size);
    const uint32 blocks_per_row = (picture.width + 3) / 4;
    Parallelize((picture.height + 3) / 4, [&](uint32 first_row, uint32 end_row)
    {
        uint8 texels[16 * 4];
        for (uint32 row = first_row; row < end_row; row++)
        {
            for (uint32 column = 0; column < blocks_per_row; column++)
            {
                for (uint32 i = 0; i < 16; i++) // Repeats the last texels if the block isn't full
                {
                    std::memcpy(texels + i * 4, picture.At(
                        std::min(column * 4 + i % 4, picture.width - 1), std::min(row * 4 + i / 4, picture.height - 1)), 4);
                }
                encode_block(texels, &out[start + (size_t(row) * blocks_per_row + column) * block_size]);
            }
        }
    });
}

void Encode(BlockFormat const& format, Picture const& picture, Bytes& out)
{
    Encode(format.size, [&format](uint8 const* rgba, uint8* block) { EncodeBlock(format, rgba, block); }, picture, out);
}

void EncodeNormalBlock(uint8 const* rgba, uint8* block)
{
    uint8 normals[16 * 2];
    for (int i = 0; i < 16; i++)
    {
        normals[i * 2] = rgba[i * 4];
        normals[i * 2 + 1] = rgba[i * 4 + 1];
    }
    stb_compress_bc5_block(block, normals);
}

/// Every new texel is the average of the area it covers
/// @param is_cutout Transparent texels have no colour (DXT1), leave them out
Picture Resize(Picture const& source, uint32 width, uint32 height, bool is_cutout)
{
    Picture result(width, height);
    if (source.width == width * 2 && source.height == height * 2) // The usual mipmap, much faster
    {
        Parallelize(height, [&](uint32 first_row, uint32 end_row)
        {
            for (uint32 y = first_row; y < end_row; y++)
            {
                for (uint32 x = 0; x < width; x++)
                {
                    uint8 const* upper = source.At(x * 2, y * 2);
                    uint8 const* lower = source.At(x * 2, y * 2 + 1);
                    uint8 const* texels[4] = { upper, upper + 4, lower, lower + 4 };
                    uint32 sums[4] = {};
                    uint32 num_coloured = 0;
                    for (uint8 const* texel : texels)
                    {
                        if (!is_cutout || texel[3] != 0)
                        {
                            for (int c = 0; c < 4; c++) { sums[c] += texel[c]; }
                            num_coloured++;
                        }
                    }
                    uint8* texel = result.At(x, y);
                    for (int c = 0; c < 3 && num_coloured > 0; c++) { texel[c] = static_cast<uint8>((sums[c] + num_coloured / 2) / num_coloured); }
                    texel[3] = static_cast<uint8>((sums[3] + 2) / 4);
                }
            }
        });
        return result;
    }

    const float scale_x = float(source.width) / width;
    const float scale_y = float(source.height) / height;
    const float area = scale_x * scale_y;
    auto get_overlap = [](uint32 texel, float start, float end) { return std::min(texel + 1.f, end) - std::max(float(texel), start); };

    Parallelize(height, [&](uint32 first_row, uint32 end_row)
    {
        for (uint32 y = first_row; y < end_row; y++)
        {
            const float top = y * scale_y, bottom = std::min(top + scale_y, float(source.height));
            for (uint32 x = 0; x < width; x++)
            {
                const float left = x * scale_x, right = std::min(left + scale_x, float(source.width));
                float sums[4] = {};
                float colour_weight = 0.f;
                for (uint32 sy = uint32(top); sy < source.height && sy < bottom; sy++)
                {
                    const float weight_y = get_overlap(sy, top, bottom);
                    for (uint32 sx = uint32(left); sx < source.width && sx < right; sx++)
                    {
                        const float weight = weight_y * get_overlap(sx, left, right);
                        uint8 const* texel = source.At(sx, sy);
                        sums[3] += weight * texel[3];
                        if (!is_cutout || texel[3] != 0)
                        {
                            for (int c = 0; c < 3; c++) { sums[c] += weight * texel[c]; }
                            colour_weight += weight;
                        }
                    }
                }
                uint8* texel = result.At(x, y);
                for (int c = 0; c < 3; c++)
                {
                    texel[c] = (colour_weight > 0.f) ? static_cast<uint8>(std::min(sums[c] / colour_weight + 0.5f, 255.f)) : 0;
                }
                texel[3] = static_cast<uint8>(std::min(sums[3] / area + 0.5f, 255.f));
            }
        }
    });
    return result;
}

} // namespace

DataStreamPtr CompleteDxtTexture(DataStreamPtr const& stream, uint32 num_mipmaps)
{
    RenderSystem* render_system = Root::getSingleton().getRenderSystem();
    if (render_system == nullptr || render_system->getCapabilities() == nullptr
        || !render_system->getCapabilities()->hasCapability(RSC_TEXTURE_COMPRESSION_DXT)
        || render_system->getCapabilities()->hasCapability(RSC_AUTOMIPMAP_COMPRESSED)) // OpenGL
    {
        return stream;
    }

    DdsHeader header;
    const size_t start = stream->tell();
    const bool is_dxt = stream->read(header.bytes, DdsHeader::SIZE) == DdsHeader::SIZE && header.IsDxt();
    const uint32 width = is_dxt ? header.Get(DdsHeader::WIDTH) : 0;
    const uint32 height = is_dxt ? header.Get(DdsHeader::HEIGHT) : 0;
    const bool is_block_aligned = width % 4 == 0 && height % 4 == 0;
    const bool is_complete = is_block_aligned && (num_mipmaps == 0 || header.HasMipmaps());
    if (!is_dxt || width == 0 || height == 0 || width > USHRT_MAX || height > USHRT_MAX || is_complete
        || (header.Get(DdsHeader::CAPS2) & DdsHeader::CAPS2_VOLUME) != 0)
    {
        stream->seek(start);
        return stream;
    }

    const BlockFormat format(static_cast<char>(header.bytes[DdsHeader::FOURCC + 3]));
    const uint32 num_faces = (header.Get(DdsHeader::CAPS2) & DdsHeader::CAPS2_CUBEMAP) ? 6 : 1;
    const size_t base_size = format.GetSize(width, height);
    size_t face_size = 0; // With the mipmaps of the file, which are left out
    for (uint32 level = 0; level < (header.HasMipmaps() ? header.Get(DdsHeader::NUM_LEVELS) & 0xFF : 1); level++)
    {
        face_size += format.GetSize(std::max(width >> level, 1u), std::max(height >> level, 1u));
    }
    Bytes source(face_size * (num_faces - 1) + base_size);
    if (stream->read(source.data(), source.size()) != source.size()) // Damaged, let OGRE report it
    {
        stream->seek(start);
        return stream;
    }

    const uint32 new_width = (width + 3) & ~3u;
    const uint32 new_height = (height + 3) & ~3u;
    num_mipmaps = std::min<uint32>(num_mipmaps, Bitwise::mostSignificantBitSet(std::max(new_width, new_height)));

    header.Set(DdsHeader::WIDTH, new_width);
    header.Set(DdsHeader::HEIGHT, new_height);
    header.Set(DdsHeader::LINEAR_SIZE, static_cast<uint32>(format.GetSize(new_width, new_height)));
    header.Set(DdsHeader::NUM_LEVELS, num_mipmaps + 1);
    header.Set(DdsHeader::FLAGS, header.Get(DdsHeader::FLAGS) | DdsHeader::FLAG_NUM_LEVELS);
    header.Set(DdsHeader::CAPS, header.Get(DdsHeader::CAPS) | DdsHeader::CAPS_COMPLEX | DdsHeader::CAPS_MIPMAP);

    Bytes result(header.bytes, header.bytes + DdsHeader::SIZE);
    for (uint32 face = 0; face < num_faces; face++)
    {
        uint8 const* blocks = source.data() + face * face_size;
        Picture picture = Decode(format, blocks, width, height);
        if (is_block_aligned)
        {
            result.insert(result.end(), blocks, blocks + base_size);
        }
        else
        {
            picture = Resize(picture, new_width, new_height, format.has_cutout);
            Encode(format, picture, result);
        }
        for (uint32 mipmap = 1; mipmap <= num_mipmaps; mipmap++)
        {
            picture = Resize(picture, std::max(picture.width / 2, 1u), std::max(picture.height / 2, 1u), format.has_cutout);
            Encode(format, picture, result);
        }
    }

    DataStreamPtr completed(OGRE_NEW MemoryDataStream(stream->getName(), result.size()));
    std::memcpy(static_cast<MemoryDataStream*>(completed.get())->getPtr(), result.data(), result.size());
    return completed;
}

bool DecompressDxt(Image const& src, Image& dst)
{
    if (src.getFormat() < PF_DXT1 || src.getFormat() > PF_DXT5)
        return false;

    const BlockFormat format(static_cast<char>('1' + (src.getFormat() - PF_DXT1)));
    const Picture picture = Decode(format, src.getData(), src.getWidth(), src.getHeight());
    dst.create(PF_BYTE_RGBA, picture.width, picture.height);
    std::memcpy(dst.getData(), picture.rgba.data(), picture.rgba.size());
    return true;
}

bool CompressPicture(Image const& src, uint32 width, uint32 height, PixelFormat format, Image& dst)
{
    Image rgba;
    if (!DecompressDxt(src, rgba))
    {
        if (PixelUtil::isCompressed(src.getFormat()))
            return false;

        rgba.create(PF_BYTE_RGBA, src.getWidth(), src.getHeight());
        PixelUtil::bulkPixelConversion(src.getPixelBox(), rgba.getPixelBox());
    }
    if (rgba.getWidth() < width || rgba.getHeight() < height) // `Resize()` would show the texels as squares
    {
        Image larger(PF_BYTE_RGBA, std::max(width, rgba.getWidth()), std::max(height, rgba.getHeight()));
        Image::scale(rgba.getPixelBox(), larger.getPixelBox(), Image::FILTER_BILINEAR);
        rgba = larger;
    }

    Picture picture(rgba.getWidth(), rgba.getHeight());
    std::memcpy(picture.rgba.data(), rgba.getData(), picture.rgba.size());
    for (size_t i = 3; i < picture.rgba.size(); i += 4) { picture.rgba[i] = 255; } // Gloss or height, DXT1 would cut holes there
    if (picture.width != width || picture.height != height) { picture = Resize(picture, width, height, /*is_cutout:*/false); }

    const uint32 num_mipmaps = Bitwise::mostSignificantBitSet(std::min(width, height)) - 2;
    const BlockFormat dxt1('1');
    Bytes blocks;
    for (uint32 mipmap = 0; mipmap <= num_mipmaps; mipmap++)
    {
        if (mipmap > 0) { picture = Resize(picture, picture.width / 2, picture.height / 2, /*is_cutout:*/false); }
        if (format == PF_BC5_UNORM)
            Encode(16, EncodeNormalBlock, picture, blocks);
        else
            Encode(dxt1, picture, blocks);
    }
    dst.create(format, width, height, 1, 1, num_mipmaps);
    if (dst.getSize() != blocks.size())
        return false;

    std::memcpy(dst.getData(), blocks.data(), blocks.size());
    return true;
}

} // namespace RoR
