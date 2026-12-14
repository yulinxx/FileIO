/**
 * @file NativeDocumentRegressionTests.cpp
 * @brief 原生格式（.apr/.apr3d）回归测试
 *
 * 从 FileIORegressionTests 拆出：FILEIO_NATIVE=OFF 时本文件不参与测试构建。
 */

#include <gtest/gtest.h>

#include "Engine/AprEntity/AprEntity.h"
#include "FileIO/FileIOManager.h"
#include "FileIO/FileFormat.h"
#include "FileIO/AprSerializer.h"
#include "FileIO/AprDocument.h"
#include "FileIO/FioTypes.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

TEST(FileIORegressionTest, DetectFormat_NativeExtension)
{
    Fio::FileIOManager mgr;
    auto format = mgr.detectFormat("C:\\test\\drawing.apr");
    EXPECT_NE(format, Fio::FileFormat::Unknown);
}

TEST(FileIORegressionTest, Serialization_DeserializeEmptyData)
{
    Fio::AprSerializer serializer;
    std::vector<uint8_t> emptyBuffer;
    Fio::AprDocument doc;

    Fio::BinaryBlob in{ emptyBuffer.data(), emptyBuffer.size() };
    auto result = serializer.deserializeFromMemory(in, doc);
    if (!result.success)
    {
        SUCCEED();
    }
}

TEST(FileIORegressionTest, Serialization_DeserializeCorruptedData)
{
    Fio::AprSerializer serializer;
    std::vector<uint8_t> corrupted = { 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00 };
    Fio::AprDocument doc;

    auto result = serializer.deserializeFromMemory(Fio::BinaryBlob{ corrupted.data(), corrupted.size() }, doc);
    EXPECT_FALSE(result.success);
}

// ---- 文档有效性检查 ----

TEST(FileIORegressionTest, AprDocument_DefaultIsEmpty)
{
    Fio::AprDocument doc;
    EXPECT_TRUE(doc.entityCount() == 0);
}

TEST(FileIORegressionTest, AprDocument_MoveSemantics)
{
    Fio::AprDocument doc;
    // 空文档移动也应安全
    Fio::AprDocument moved = std::move(doc);
    EXPECT_TRUE(moved.entityCount() == 0);
    EXPECT_TRUE(doc.entityCount() == 0);
}

// ---- 格式枚举完整性 ----

TEST(FileIORegressionTest, SaveLoadFile_RoundTrip)
{
    Fio::AprSerializer serializer;
    Fio::AprDocument original;
    original.setAuthor("FileIOTest");
    original.setMetadataVersion(1);

    Fio::AprLayerInfo layer;
    layer.id = 1;
    std::strcpy(layer.name, "TestLayer");
    original.addLayer(layer);

    // 保存到临时文件
    std::string tempPath = "test_roundtrip.apr";
    {
        auto result = serializer.saveToFile(tempPath.c_str(), original);
        ASSERT_TRUE(result.success) << result.errorMessage;
    }

    // 从文件加载
    Fio::AprDocument restored;
    {
        auto result = serializer.loadFromFile(tempPath.c_str(), restored);
        ASSERT_TRUE(result.success) << result.errorMessage;
    }

    EXPECT_STREQ(restored.author(), "FileIOTest");
    ASSERT_EQ(restored.layerCount(), 1u);
    Fio::AprLayerInfo restoredLayer;
    ASSERT_TRUE(restored.getLayerAt(0, restoredLayer));
    EXPECT_STREQ(restoredLayer.name, "TestLayer");

    // 清理临时文件
    std::remove(tempPath.c_str());
}

TEST(FileIORegressionTest, LoadFromNonexistentFile)
{
    Fio::AprSerializer serializer;
    Fio::AprDocument doc;

    auto result = serializer.loadFromFile("/nonexistent/path/never_exists.apr", doc);
    EXPECT_FALSE(result.success);
    EXPECT_TRUE(result.errorMessage[0] != '\0');
}

TEST(FileIORegressionTest, SaveToInvalidPath)
{
    Fio::AprSerializer serializer;
    Fio::AprDocument doc;

    auto result = serializer.saveToFile("", doc);
    EXPECT_FALSE(result.success);
    EXPECT_TRUE(result.errorMessage[0] != '\0');
}

// ---- 导入导出端到端测试 ----

TEST(FileIORegressionTest, MultipleLayersRoundTrip)
{
    Fio::AprSerializer serializer;
    Fio::AprDocument original;

    for (int i = 0; i < 10; ++i)
    {
        Fio::AprLayerInfo layer;
        layer.id = static_cast<uint32_t>(i + 1);
        std::strcpy(layer.name, ("Layer" + std::to_string(i + 1)).c_str());
        layer.color = 0xFF0000 + i * 0x100;
        layer.visible = (i % 2 == 0);
        layer.locked = (i % 3 == 0);
        original.addLayer(layer);
    }

    std::string tempPath = "test_multilayer_roundtrip.apr";
    {
        auto result = serializer.saveToFile(tempPath.c_str(), original);
        ASSERT_TRUE(result.success) << result.errorMessage;
    }

    Fio::AprDocument restored;
    {
        auto result = serializer.loadFromFile(tempPath.c_str(), restored);
        ASSERT_TRUE(result.success) << result.errorMessage;
    }

    ASSERT_EQ(restored.layerCount(), 10u);
    for (int i = 0; i < 10; ++i)
    {
        Fio::AprLayerInfo layer;
        ASSERT_TRUE(restored.getLayerAt(static_cast<size_t>(i), layer));
        EXPECT_STREQ(layer.name, ("Layer" + std::to_string(i + 1)).c_str());
        EXPECT_EQ(layer.visible, (i % 2 == 0));
        EXPECT_EQ(layer.locked, (i % 3 == 0));
    }

    std::remove(tempPath.c_str());
}

TEST(FileIORegressionTest, CompleteMetadataRoundTrip)
{
    Fio::AprSerializer serializer;
    Fio::AprDocument original;
    original.setMetadataVersion(3);
    original.setMetadataFileVersion(7);
    original.setAuthor("CompleteTestAuthor");
    original.setSoftwareName("April");
    original.setSoftwareVersion("2.0.0");
    original.setCreatedTime("2026-01-01T00:00:00Z");
    original.setModifiedTime("2026-07-30T12:00:00Z");
    original.setOperatingSystem("Windows 11");
    original.setDescription("Complete metadata round-trip test document");

    std::string tempPath = "test_metadata_roundtrip.apr";
    {
        auto result = serializer.saveToFile(tempPath.c_str(), original);
        ASSERT_TRUE(result.success) << result.errorMessage;
    }

    Fio::AprDocument restored;
    {
        auto result = serializer.loadFromFile(tempPath.c_str(), restored);
        ASSERT_TRUE(result.success) << result.errorMessage;
    }

    EXPECT_EQ(restored.metadataVersion(), 3);
    EXPECT_EQ(restored.metadataFileVersion(), 7);
    EXPECT_STREQ(restored.author(), "CompleteTestAuthor");
    EXPECT_STREQ(restored.softwareName(), "April");
    EXPECT_STREQ(restored.softwareVersion(), "2.0.0");
    EXPECT_STREQ(restored.createdTime(), "2026-01-01T00:00:00Z");
    EXPECT_STREQ(restored.modifiedTime(), "2026-07-30T12:00:00Z");
    EXPECT_STREQ(restored.operatingSystem(), "Windows 11");
    EXPECT_STREQ(restored.description(), "Complete metadata round-trip test document");

    std::remove(tempPath.c_str());
}

TEST(FileIORegressionTest, FileIOManager_FormatDetection_AllFormats)
{
    Fio::FileIOManager mgr;

    struct FormatCase
    {
        const char* ext;
        Fio::FileFormat expected;
    };

    std::vector<FormatCase> cases = {
        { "dxf", Fio::FileFormat::DXF },
        { "svg", Fio::FileFormat::SVG },
        { "apr", Fio::FileFormat::Native },
        { "apr3d", Fio::FileFormat::Native3D },
        { "plt", Fio::FileFormat::PLT },
        { "ai", Fio::FileFormat::AI },
        { "pdf", Fio::FileFormat::PDF },
        { "step", Fio::FileFormat::STEP },
        { "stp", Fio::FileFormat::STEP },
    };

    for (const auto& c : cases)
    {
        auto format = mgr.detectFormat((std::string("file.") + c.ext).c_str());
        EXPECT_EQ(format, c.expected) << "Extension: " << c.ext;
    }
}

// ---- 序列化一致性测试 ----

TEST(FileIORegressionTest, Serialization_Idempotent)
{
    // 多次序列化/反序列化应产生相同结果
    Fio::AprSerializer serializer;
    Fio::AprDocument original;
    original.setAuthor("IdempotentTest");

    std::vector<uint8_t> data1, data2;
    Fio::BinaryBlobOut q1, q2;
    auto r1 = serializer.serializeToMemory(original, &q1);
    auto r2 = serializer.serializeToMemory(original, &q2);
    ASSERT_TRUE(r1.success);
    ASSERT_TRUE(r2.success);
    data1.resize(q1.written);
    data2.resize(q2.written);
    Fio::BinaryBlobOut o1{ data1.data(), data1.size(), 0 };
    Fio::BinaryBlobOut o2{ data2.data(), data2.size(), 0 };
    r1 = serializer.serializeToMemory(original, &o1);
    r2 = serializer.serializeToMemory(original, &o2);
    ASSERT_TRUE(r1.success);
    ASSERT_TRUE(r2.success);
    EXPECT_EQ(data1, data2);

    Fio::AprDocument restored1, restored2;
    auto r3 = serializer.deserializeFromMemory(Fio::BinaryBlob{ data1.data(), data1.size() }, restored1);
    auto r4 = serializer.deserializeFromMemory(Fio::BinaryBlob{ data1.data(), data1.size() }, restored2);
    ASSERT_TRUE(r3.success);
    ASSERT_TRUE(r4.success);
    EXPECT_STREQ(restored1.author(), restored2.author());
}

TEST(FileIORegressionTest, Serialization_EmptyDocumentIsValid)
{
    Fio::AprSerializer serializer;
    Fio::AprDocument emptyDoc;

    Fio::BinaryBlobOut query;
    auto result = serializer.serializeToMemory(emptyDoc, &query);
    ASSERT_TRUE(result.success);
    EXPECT_GT(query.written, 0u);  // 空文档也能序列化出有效数据
}

// ---- IGES (UG) 导入解析测试 ----


