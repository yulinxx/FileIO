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

#include "FileIO/FileIOManager.h"
#include "FileIO/FileFormat.h"
#include "FileIO/Parsers/UgParser.h"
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