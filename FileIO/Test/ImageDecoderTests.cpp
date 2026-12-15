// ImageUtils 文件与内存解码测试。
//
// 使用最小图像验证 stb(PNG/BMP/JPEG)、WebP、TIFF 的实际解码路径，
// 同时固定空输入、损坏数据、缺失文件和输出参数复位行为。

#include <gtest/gtest.h>

#include "FileIO/ImageUtils.h"

#include <webp/encode.h>
#include <tiffio.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    const std::vector<unsigned char> kRgba = {
        255, 0, 0, 255,
        0, 255, 0, 128,
    };

    std::filesystem::path imageTempPath(const std::string& name)
    {
        return std::filesystem::temp_directory_path() / name;
    }

    bool writeBytes(const std::filesystem::path& path, const std::vector<unsigned char>& bytes)
    {
        std::ofstream out(path, std::ios::binary);
        if (!out)
        {
            return false;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    }

    std::vector<unsigned char> makePng()
    {
        // 1x1、RGBA、非交错 PNG；CRC 由以下辅助函数实时计算。
        static const unsigned char signature[] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
        static const unsigned char ihdrData[] = {
            0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0,
        };
        static const unsigned char idat[] = {
            0x78, 0x01, 0x63, 0xF8, 0xCF, 0xC0, 0xF0, 0x1F, 0x00, 0x05, 0x00, 0x02, 0xFF, 0x89, 0x9A, 0x3C,
        };

        std::vector<unsigned char> png(signature, signature + sizeof(signature));
        auto appendBigEndian32 = [&png](uint32_t value) {
            png.push_back(static_cast<unsigned char>((value >> 24) & 0xFFu));
            png.push_back(static_cast<unsigned char>((value >> 16) & 0xFFu));
            png.push_back(static_cast<unsigned char>((value >> 8) & 0xFFu));
            png.push_back(static_cast<unsigned char>(value & 0xFFu));
        };

        auto appendChunk = [&png, &appendBigEndian32](const char type[4], const unsigned char* data, uint32_t length) {
            appendBigEndian32(length);
            const size_t typeOffset = png.size();
            png.insert(png.end(), type, type + 4);
            png.insert(png.end(), data, data + length);

            // 测试数据仅需标准 CRC32；使用逐位实现避免引入 zlib 链接差异。
            uint32_t crc = 0xFFFFFFFFu;
            for (size_t i = typeOffset; i < png.size(); ++i)
            {
                crc ^= png[i];
                for (int bit = 0; bit < 8; ++bit)
                {
                    crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
                }
            }
            crc ^= 0xFFFFFFFFu;
            appendBigEndian32(crc);
        };

        appendChunk("IHDR", ihdrData, sizeof(ihdrData));
        appendChunk("IDAT", idat, sizeof(idat));
        appendChunk("IEND", nullptr, 0);
        return png;
    }

    std::vector<unsigned char> makeWebP()
    {
        unsigned char* encoded = nullptr;
        const size_t size = WebPEncodeLosslessRGBA(kRgba.data(), 2, 1, 2 * 4, &encoded);
        std::vector<unsigned char> result;
        if (size > 0 && encoded != nullptr)
        {
            result.assign(encoded, encoded + size);
        }
        WebPFree(encoded);
        return result;
    }

    bool writeTiff(const std::filesystem::path& path)
    {
        TIFF* tif = TIFFOpen(path.string().c_str(), "w");
        if (tif == nullptr)
        {
            return false;
        }
        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, 2u);
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, 1u);
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 4u);
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8u);
        TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
        uint16_t extraSample = EXTRASAMPLE_ASSOCALPHA;
        TIFFSetField(tif, TIFFTAG_EXTRASAMPLES, 1, &extraSample);
        TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
        const int written = TIFFWriteScanline(tif, const_cast<unsigned char*>(kRgba.data()), 0, 0);
        TIFFClose(tif);
        return written >= 0;
    }

    void expectSinglePixelPng(const Fio::ImageInfo& info)
    {
        EXPECT_TRUE(info.isValid);
        EXPECT_EQ(info.width, 1);
        EXPECT_EQ(info.height, 1);
        EXPECT_FALSE(info.dpiValid);
    }
}  // namespace

TEST(ImageUtilsInputTest, NullEmptyAndMissingInputsFailCleanly)
{
    EXPECT_FALSE(Fio::readImageInfo(nullptr).isValid);
    EXPECT_FALSE(Fio::readImageInfo("").isValid);
    EXPECT_FALSE(Fio::readImageInfo("/definitely/missing/fileio-image.png").isValid);

    std::vector<unsigned char> rgba(16, 0xAA);
    int width = 123;
    int height = 456;
    EXPECT_FALSE(Fio::loadImageToRgba(nullptr, rgba, width, height));
    EXPECT_FALSE(Fio::loadImageToRgba("", rgba, width, height));
    EXPECT_FALSE(Fio::loadImageToRgba("/definitely/missing/fileio-image.png", rgba, width, height));
    EXPECT_FALSE(Fio::loadImageToRgbaFromMemory(nullptr, 4, rgba, width, height));
    EXPECT_FALSE(Fio::loadImageToRgbaFromMemory(kRgba.data(), 0, rgba, width, height));
    EXPECT_FALSE(Fio::loadImageToRgbaFromMemory(kRgba.data(), kRgba.size(), rgba, width, height));
}

TEST(ImageUtilsInputTest, TruncatedAndMalformedImagesAreRejected)
{
    const std::vector<unsigned char> png = makePng();
    ASSERT_FALSE(png.empty());
    const auto badPath = imageTempPath("apr_image_truncated.png");
    ASSERT_TRUE(writeBytes(badPath, std::vector<unsigned char>(png.begin(), png.begin() + 20)));
    EXPECT_FALSE(Fio::readImageInfo(badPath.string().c_str()).isValid);

    std::vector<unsigned char> rgba;
    int width = 0;
    int height = 0;
    EXPECT_FALSE(Fio::loadImageToRgba(badPath.string().c_str(), rgba, width, height));
    EXPECT_FALSE(Fio::loadImageToRgbaFromMemory(png.data(), 12, rgba, width, height));
    EXPECT_TRUE(rgba.empty());
    std::filesystem::remove(badPath);

    const auto garbagePath = imageTempPath("apr_image_garbage.bin");
    ASSERT_TRUE(writeBytes(garbagePath, std::vector<unsigned char>(128, 0x5A)));
    EXPECT_FALSE(Fio::loadImageToRgba(garbagePath.string().c_str(), rgba, width, height));
    EXPECT_FALSE(Fio::readImageInfo(garbagePath.string().c_str()).isValid);
    std::filesystem::remove(garbagePath);
}

TEST(ImageUtilsPngTest, FileAndMemoryDecodePreserveRgba)
{
    const std::vector<unsigned char> png = makePng();
    ASSERT_FALSE(png.empty());

    std::vector<unsigned char> decoded;
    int width = 0;
    int height = 0;
    ASSERT_TRUE(Fio::loadImageToRgbaFromMemory(png.data(), png.size(), decoded, width, height));
    EXPECT_EQ(width, 1);
    EXPECT_EQ(height, 1);
    ASSERT_EQ(decoded.size(), 4u);

    const auto path = imageTempPath("apr_image_1x1.png");
    ASSERT_TRUE(writeBytes(path, png));
    const Fio::ImageInfo info = Fio::readImageInfo(path.string().c_str());
    expectSinglePixelPng(info);

    decoded.clear();
    width = height = 0;
    ASSERT_TRUE(Fio::loadImageToRgba(path.string().c_str(), decoded, width, height));
    EXPECT_EQ(width, 1);
    EXPECT_EQ(height, 1);
    EXPECT_EQ(decoded.size(), 4u);
    std::filesystem::remove(path);
}

TEST(ImageUtilsStbTest, BmpAndJpegDecodeThroughStb)
{
    const auto bmpPath = imageTempPath("apr_image_2x1.bmp");
    const auto jpgPath = imageTempPath("apr_image_2x1.jpg");
    ASSERT_NE(stbi_write_bmp(bmpPath.string().c_str(), 2, 1, 4, kRgba.data()), 0);
    ASSERT_NE(stbi_write_jpg(jpgPath.string().c_str(), 2, 1, 4, kRgba.data(), 95), 0);

    for (const auto& path : { bmpPath, jpgPath })
    {
        std::vector<unsigned char> decoded;
        int width = 0;
        int height = 0;
        ASSERT_TRUE(Fio::loadImageToRgba(path.string().c_str(), decoded, width, height)) << path;
        EXPECT_EQ(width, 2);
        EXPECT_EQ(height, 1);
        EXPECT_EQ(decoded.size(), kRgba.size());
        EXPECT_TRUE(Fio::readImageInfo(path.string().c_str()).isValid) << path;
        std::filesystem::remove(path);
    }
}

TEST(ImageUtilsWebPTest, LosslessRgbaDecodesThroughWebPDecoder)
{
    const std::vector<unsigned char> webp = makeWebP();
    ASSERT_FALSE(webp.empty());
    const auto path = imageTempPath("apr_image_2x1.webp");
    ASSERT_TRUE(writeBytes(path, webp));

    std::vector<unsigned char> decoded;
    int width = 0;
    int height = 0;
    ASSERT_TRUE(Fio::loadImageToRgba(path.string().c_str(), decoded, width, height));
    EXPECT_EQ(width, 2);
    EXPECT_EQ(height, 1);
    ASSERT_EQ(decoded.size(), kRgba.size());
    for (size_t i = 0; i < kRgba.size(); ++i)
    {
        EXPECT_EQ(decoded[i], kRgba[i]) << "byte=" << i;
    }
    std::filesystem::remove(path);
}

TEST(ImageUtilsTiffTest, UncompressedRgbaDecodesThroughLibTiff)
{
    const auto path = imageTempPath("apr_image_2x1.tif");
    ASSERT_TRUE(writeTiff(path));

    std::vector<unsigned char> decoded;
    int width = 0;
    int height = 0;
    ASSERT_TRUE(Fio::loadImageToRgba(path.string().c_str(), decoded, width, height));
    EXPECT_EQ(width, 2);
    EXPECT_EQ(height, 1);
    EXPECT_EQ(decoded.size(), kRgba.size());
    std::filesystem::remove(path);
}
