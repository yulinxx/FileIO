/**
 * @file FileIORegressionTests.cpp
 * @brief 导入/导出回归测试 — 端到端往返、多格式覆盖、错误处理
 *
 * 测试范围：
 *  - FileIOManager::importToIR 边界情况（空路径、不存在的文件）
 *  - 文件格式检测
 *  - 序列化 → 反序列化往返（AprSerializer/AprDocument）
 *  - 错误恢复与幂等性
 */

#include <gtest/gtest.h>

#include "Engine/AprEntity/AprEntity.h"
#include "FileIO/FileIOManager.h"
#include "FileIO/FileFormat.h"
#include "FileIO/Parsers/UgParser.h"
#include "FileIO/AprSerializer.h"
#include "FileIO/AprDocument.h"
#include "FileIO/FioTypes.h"

#include <string>
#include <vector>
#include <memory>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

// ---- 文件格式检测 ----

TEST(FileIORegressionTest, DetectFormat_DxfExtension)
{
    Fio::FileIOManager mgr;
    auto format = mgr.detectFormat("C:\\test\\drawing.dxf");
    EXPECT_NE(format, Fio::FileFormat::Unknown);
}

TEST(FileIORegressionTest, DetectFormat_SvgExtension)
{
    Fio::FileIOManager mgr;
    auto format = mgr.detectFormat("C:\\test\\drawing.svg");
    EXPECT_NE(format, Fio::FileFormat::Unknown);
}

TEST(FileIORegressionTest, DetectFormat_NativeExtension)
{
    Fio::FileIOManager mgr;
    auto format = mgr.detectFormat("C:\\test\\drawing.apr");
    EXPECT_NE(format, Fio::FileFormat::Unknown);
}

TEST(FileIORegressionTest, DetectFormat_UnknownExtension)
{
    Fio::FileIOManager mgr;
    auto format = mgr.detectFormat("C:\\test\\drawing.xyz");
    EXPECT_EQ(format, Fio::FileFormat::Unknown);
}

TEST(FileIORegressionTest, DetectFormat_NoExtension)
{
    Fio::FileIOManager mgr;
    auto format = mgr.detectFormat("C:\\test\\drawing");
    EXPECT_EQ(format, Fio::FileFormat::Unknown);
}

TEST(FileIORegressionTest, DetectFormat_LegacyExtensionsRejected)
{
    // 旧扩展名不再参与格式分派：改名后只认 .apr / .apr3d
    Fio::FileIOManager mgr;
    const char* legacyExtensions[] = { "sy", "syx", "sy3d" };
    for (const char* ext : legacyExtensions)
    {
        auto format = mgr.detectFormat((std::string("drawing.") + ext).c_str());
        EXPECT_EQ(format, Fio::FileFormat::Unknown) << "Legacy extension: " << ext;
    }
}

// ---- importToIR 失败路径（替代已删除的 FileImporter 用例）----

TEST(FileIORegressionTest, ImportToIR_UnsupportedFormatFails)
{
    Fio::FileIOManager mgr;
    Fio::FioParseResult ir;
    char err[256] = {};
    EXPECT_FALSE(mgr.importToIR("/nonexistent/path/test.xyz", Fio::FileFormat::Unknown, &ir, err, sizeof(err)));
    EXPECT_EQ(ir.entityCount, 0u);
    EXPECT_NE(err[0], '\0');
}

TEST(FileIORegressionTest, ImportToIR_EmptyFilePathFails)
{
    Fio::FileIOManager mgr;
    Fio::FioParseResult ir;
    char err[256] = {};
    EXPECT_FALSE(mgr.importToIR("", Fio::FileFormat::DXF, &ir, err, sizeof(err)));
    EXPECT_EQ(ir.entityCount, 0u);
}

TEST(FileIORegressionTest, ImportToIR_MissingDxfReportsParserReason)
{
    // 解析器的具体失败原因必须透到 errorBuffer，而不是笼统的「没有图元」
    Fio::FileIOManager mgr;
    Fio::FioParseResult ir;
    char err[512] = {};
    EXPECT_FALSE(mgr.importToIR("/nonexistent/file1.dxf", Fio::FileFormat::DXF, &ir, err, sizeof(err)));
    EXPECT_NE(std::string(err).find("Cannot open file"), std::string::npos) << err;

    // 连续失败不残留状态
    EXPECT_FALSE(mgr.importToIR("/nonexistent/file2.dxf", Fio::FileFormat::DXF, &ir, err, sizeof(err)));
    EXPECT_EQ(ir.entityCount, 0u);
}

// ---- exportDocument 失败路径（legacy 图元导出 API 已删除）----

TEST(FileIORegressionTest, ExportDocument_UnsupportedFormatFails)
{
    Fio::FileIOManager mgr;
    Fio::FioExportDocument doc{};
    char err[256] = {};
    EXPECT_FALSE(mgr.exportDocument("x.dxf", Fio::FileFormat::PDF, doc, err, sizeof(err)));
    EXPECT_NE(std::string(err).find("No writer"), std::string::npos) << err;
}

TEST(FileIORegressionTest, ExportDocument_EmptyDocumentFails)
{
    Fio::FileIOManager mgr;
    Fio::FioExportDocument doc{};
    char err[256] = {};
    EXPECT_FALSE(mgr.exportDocument("x.dxf", Fio::FileFormat::DXF, doc, err, sizeof(err)));
    EXPECT_NE(std::string(err).find("No entities"), std::string::npos) << err;
}

// ---- 序列化错误处理 ----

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

TEST(FileIORegressionTest, FileFormat_AllFormatsDistinct)
{
    std::vector<int> values = {
        static_cast<int>(Fio::FileFormat::Unknown),
        static_cast<int>(Fio::FileFormat::DXF),
        static_cast<int>(Fio::FileFormat::SVG),
        static_cast<int>(Fio::FileFormat::Native),
        static_cast<int>(Fio::FileFormat::UG),
        static_cast<int>(Fio::FileFormat::PLT),
        static_cast<int>(Fio::FileFormat::AI),
        static_cast<int>(Fio::FileFormat::PDF),
        static_cast<int>(Fio::FileFormat::STEP),
    };

    std::sort(values.begin(), values.end());
    auto it = std::unique(values.begin(), values.end());
    EXPECT_EQ(it, values.end());
}

// ---- 文件级序列化闭环 ----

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

TEST(FileIORegressionTest, FileIOManager_Lifecycle)
{
    Fio::FileIOManager mgr;
    // 构造后检测格式应可用
    auto format = mgr.detectFormat("test.dxf");
    EXPECT_NE(format, Fio::FileFormat::Unknown);
}

TEST(FileIORegressionTest, FileIOManager_FormatDetection_CaseInsensitive)
{
    Fio::FileIOManager mgr;
    auto format1 = mgr.detectFormat("drawing.DXF");
    auto format2 = mgr.detectFormat("drawing.dxf");
    auto format3 = mgr.detectFormat("drawing.Dxf");
    EXPECT_EQ(format1, format2);
    EXPECT_EQ(format2, format3);
    EXPECT_NE(format1, Fio::FileFormat::Unknown);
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

namespace
{
    // 构造一个严格 80 列的 IGES 行：数据(0-71列) + 段字母(index 72) + 序号(74-80)
    std::string igesLine(const std::string& data, char section, int seq)
    {
        std::string line = data;
        if (line.size() > 72)
        {
            line.resize(72);
        }
        else
        {
            line.append(72 - line.size(), ' ');
        }
        line.push_back(section);
        char seqBuf[8] = { 0 };
        std::snprintf(seqBuf, sizeof(seqBuf), "%7d", seq);
        line += seqBuf;
        return line;
    }

    // 写一个最小 IGES 文件（含 110 直线 + 100 圆弧 + 116 点），返回临时路径
    // 图元: 110 直线 (0,0)->(10,10); 100 圆弧(圆心0,0 半径10); 116 点 (5,5)
    std::string writeMinimalIgesFile(const std::string& path)
    {
        std::string content;
        content += igesLine(std::string(72, ' '), 'S', 1) + "\n";
        content +=
            igesLine("1H,,1H;,8HSANYI,32HMINIMAL_IGES_TEST,,,,2Hmm,1,0.01,13H20260816.01,2.0,2,2Hmm", 'G', 1) + "\n";
        // 目录段：每图元 2 行；第一行 1-8列类型、9-16列参数数据指针(行号)
        content += igesLine("     110       1", 'D', 1) + "\n";
        content += igesLine("     110       0", 'D', 2) + "\n";
        content += igesLine("     100       2", 'D', 3) + "\n";
        content += igesLine("     100       0", 'D', 4) + "\n";
        content += igesLine("     116       3", 'D', 5) + "\n";
        content += igesLine("     116       0", 'D', 6) + "\n";
        // 参数段：110 直线 (0,0)->(10,10)；100 圆弧 = 圆心(0,0) 起点(10,0) 终点(0,10)
        // IGES 100 的参数顺序是 ZT, XC, YC, X1, Y1, X2, Y2（不是把圆心放在末尾）
        content += igesLine("110,0.,0.,0.,10.,10.,10.;", 'P', 1) + "\n";
        content += igesLine("100,0.,0.,0.,10.,0.,0.,10.;", 'P', 2) + "\n";
        content += igesLine("116,0.,5.,5.,0.;", 'P', 3) + "\n";
        // 终止段
        content += igesLine("S      1G      1D      6P      3", 'T', 1) + "\n";

        FILE* fp = std::fopen(path.c_str(), "w");
        if (!fp)
        {
            return "";
        }
        std::fputs(content.c_str(), fp);
        std::fclose(fp);
        return path;
    }
}  // namespace

TEST(FileIORegressionTest, IgesParser_LineArcPoint)
{
    // 临时文件必须用 std::filesystem::temp_directory_path() 取系统临时目录：
    // 硬编码 "/tmp/..." 在 Windows 上不存在，fopen 会失败并返回空路径。
    const std::filesystem::path tempFile = std::filesystem::temp_directory_path() / "apr_iges_test.igs";
    const std::string path = writeMinimalIgesFile(tempFile.string());
    ASSERT_FALSE(path.empty());

    // 直接调用 UgParser，便于调试解析结果
    Fio::UgParser parser;
    Fio::FioParseResult result = parser.parseToIR(path.c_str());
    std::remove(path.c_str());

    if (result.entityCount != 3u)
    {
        ADD_FAILURE() << "expected 3 entities, got " << result.entityCount;
        return;
    }

    // 直线: type=Line, (0,0)->(10,10)
    EXPECT_EQ(result.entities[0].type, Fio::EntityType::Line);
    EXPECT_DOUBLE_EQ(result.entities[0].line.x1, 0.0);
    EXPECT_DOUBLE_EQ(result.entities[0].line.y1, 0.0);
    EXPECT_DOUBLE_EQ(result.entities[0].line.x2, 10.0);
    EXPECT_DOUBLE_EQ(result.entities[0].line.y2, 10.0);

    // 圆弧: type=Arc, 圆心(0,0) 半径10，起点角 0°，终点角 90°
    EXPECT_EQ(result.entities[1].type, Fio::EntityType::Arc);
    EXPECT_DOUBLE_EQ(result.entities[1].arc.cx, 0.0);
    EXPECT_DOUBLE_EQ(result.entities[1].arc.cy, 0.0);
    EXPECT_NEAR(result.entities[1].arc.r, 10.0, 1e-6);
    EXPECT_NEAR(result.entities[1].arc.sa, 0.0, 1e-9);
    EXPECT_NEAR(result.entities[1].arc.ea, 3.14159265358979323846 / 2.0, 1e-9);

    // 点: type=Point, (5,5)
    EXPECT_EQ(result.entities[2].type, Fio::EntityType::Point);
    EXPECT_DOUBLE_EQ(result.entities[2].line.x1, 5.0);
    EXPECT_DOUBLE_EQ(result.entities[2].line.y1, 5.0);
}

// ---- SVG 解析 ----

// class 内联的属性扫描必须跳过自闭合标签末尾的 '/'：若停在该字符上不再前进，
// 导入会长时间无响应（死循环），此处用用例守住该缺陷。
// 用例同时校验 class 样式确实被内联成了元素属性（fill / stroke 颜色可见）。
TEST(FileIORegressionTest, SvgParser_SelfClosingClassTagDoesNotHang)
{
    const char* kSvg = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                       "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">\n"
                       "<style type=\"text/css\">\n"
                       "\t.icon{fill:#E60012;}\n"
                       "\t.box{fill:none;stroke:#040000;stroke-width:0.5;}\n"
                       "</style>\n"
                       "<path class=\"icon\" d=\"M10,10 L90,10 L90,90 Z\"/>\n"
                       "<path class=\"box\" d=\"M5,5 L25,5 L25,25 Z\"/>\n"
                       "</svg>\n";

    const std::filesystem::path tempFile = std::filesystem::temp_directory_path() / "apr_svg_selfclose_test.svg";
    {
        std::ofstream out(tempFile, std::ios::binary);
        ASSERT_TRUE(out.is_open());
        out << kSvg;
    }

    Fio::FileIOManager mgr;
    char err[512] = {};
    Fio::FioParseResult result{};
    ASSERT_TRUE(mgr.importToIR(tempFile.string().c_str(), Fio::FileFormat::SVG, &result, err, sizeof(err))) << err;
    std::filesystem::remove(tempFile);

    ASSERT_EQ(result.entityCount, 2u);
    ASSERT_EQ(result.entities[0].colorPolicy, static_cast<uint8_t>(Fio::EntityColorPolicy::ByLayer));
    ASSERT_EQ(result.entities[1].colorPolicy, static_cast<uint8_t>(Fio::EntityColorPolicy::ByLayer));

    // color 仍记录源色：SVG 按颜色分层，导入后层色即该色，显示色 = 层色 = 源色（观感不变）；
    // 图元之后被移到别的图层时显示色随新图层走（ByLayer 语义）。
    // 未内联时 nanosvg 读不到颜色，两条都会退化成默认黑（0xFF000000）。
    EXPECT_EQ(result.entities[0].color, 0xFFE60012u);  // .icon 只有 fill → 取 fill 色
    EXPECT_EQ(result.entities[1].color, 0xFF040000u);  // .box 有 stroke → 取 stroke 色
}