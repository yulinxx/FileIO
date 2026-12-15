// 解析正确性测试（补充既有按格式拆分的用例）
//
// 覆盖目标：FormatRegistry / 工厂注册面、IGES 参数布局与多行参数、PLT 常用指令、
// SVG 路径/文本/纯填充开关、OBJ 换行与警告路径、二进制 STL。
// 这里不重复 DXF/SVG 群组等已有专项用例，只补「文件解析结果是否正确」这条主线。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/FileIOManager.h"
#include "FileIO/FileParserFactory.h"
#include "FileIO/FileFormat.h"
#include "FileIO/FioTypes.h"
#include "FileIO/IFileParser.h"
#include "FileIO/Parsers/ObjParser.h"
#include "FileIO/Parsers/StlParser.h"
#include "FileIO/Parsers/UgParser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace
{
    constexpr double kPi = 3.14159265358979323846;

    std::filesystem::path pcTempPath(const std::string& fileName)
    {
        return std::filesystem::temp_directory_path() / fileName;
    }

    bool pcWriteText(const std::filesystem::path& path, const std::string& content)
    {
        std::ofstream out(path, std::ios::binary);
        if (!out)
        {
            return false;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        return out.good();
    }

    bool pcWriteBinary(const std::filesystem::path& path, const std::vector<uint8_t>& bytes)
    {
        std::ofstream out(path, std::ios::binary);
        if (!out)
        {
            return false;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return out.good();
    }

    void pcRemoveFile(const std::filesystem::path& path)
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }

    /// 读取图元扩展数据块里的 double 序列
    std::vector<double> pcReadDoubles(const Fio::FioParseResult& r, const Fio::EntityInfo& e)
    {
        if (e.extensionDataSize == 0 || r.extensionBlob.data == nullptr)
        {
            return {};
        }
        const auto* raw = reinterpret_cast<const double*>(r.extensionBlob.data + e.extensionDataOffset);
        return std::vector<double>(raw, raw + e.extensionDataSize / sizeof(double));
    }

    // ---- 最小 IGES 构造工具 ----

    /// 严格 80 列 IGES 行：数据(1-72) + 段字母(73) + 7 位行号(74-80)
    std::string pcIgesLine(std::string data, char section, int seq)
    {
        if (data.size() > 72)
        {
            data.resize(72);
        }
        else
        {
            data.append(72 - data.size(), ' ');
        }
        data.push_back(section);
        char seqBuf[8] = {};
        std::snprintf(seqBuf, sizeof(seqBuf), "%7d", seq);
        data += seqBuf;
        data.push_back('\n');
        return data;
    }

    /// 单图元 IGES：directoryType/C 为图元类型，pLines 为参数段原始文本（可多行）
    std::string pcMakeIges(int entityType, const std::vector<std::string>& pLines)
    {
        std::string content;
        content += pcIgesLine("", 'S', 1);
        content += pcIgesLine("1H,,1H;,8HTEST,32HTEST,,,,2Hmm,1,0.01,13H20260816.01,2.0,2,2Hmm", 'G', 1);

        std::string dir;
        char typeBuf[9] = {};
        std::snprintf(typeBuf, sizeof(typeBuf), "%8d", entityType);
        dir = typeBuf + std::string("       1");
        content += pcIgesLine(dir, 'D', 1);
        content += pcIgesLine(typeBuf + std::string("       0"), 'D', 2);

        for (size_t i = 0; i < pLines.size(); ++i)
        {
            content += pcIgesLine(pLines[i], 'P', static_cast<int>(i + 1));
        }
        content += pcIgesLine("S      1G      1D      2P      " + std::to_string(pLines.size()), 'T', 1);
        return content;
    }

    // ---- 最小二进制 STL 构造工具 ----

    void pcAppendFloat(std::vector<uint8_t>& out, float v)
    {
        uint8_t buf[sizeof(float)] = {};
        std::memcpy(buf, &v, sizeof(float));
        out.insert(out.end(), buf, buf + sizeof(float));
    }

    std::vector<uint8_t> pcMakeBinaryStl(float nx, float ny, float nz)
    {
        std::vector<uint8_t> data;
        const std::string header(80, ' ');
        data.insert(data.end(), header.begin(), header.end());

        const uint32_t triCount = 1;
        uint8_t countBuf[4] = {};
        std::memcpy(countBuf, &triCount, 4);
        data.insert(data.end(), countBuf, countBuf + 4);

        pcAppendFloat(data, nx);
        pcAppendFloat(data, ny);
        pcAppendFloat(data, nz);
        const float verts[9] = { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
        for (float v : verts)
        {
            pcAppendFloat(data, v);
        }
        uint8_t attr[2] = {};
        data.insert(data.end(), attr, attr + 2);
        return data;
    }
}  // namespace

// ============================================================================
// FormatRegistry / 工厂注册面
// ============================================================================

TEST(FormatRegistryTest, AllExtensionsMapToExpectedFormat)
{
    struct Case
    {
        const char* ext;
        Fio::FileFormat expected;
    };
    const Case cases[] = {
        { "dxf", Fio::FileFormat::DXF },       { "plt", Fio::FileFormat::PLT },
        { "hpgl", Fio::FileFormat::PLT },      { "svg", Fio::FileFormat::SVG },
        { "svgz", Fio::FileFormat::SVG },      { "prt", Fio::FileFormat::UG },
        { "igs", Fio::FileFormat::UG },        { "iges", Fio::FileFormat::UG },
        { "stp", Fio::FileFormat::STEP },      { "step", Fio::FileFormat::STEP },
        { "pdf", Fio::FileFormat::PDF },       { "ai", Fio::FileFormat::AI },
#if FILEIO_NATIVE
        { "apr", Fio::FileFormat::Native },    { "apr3d", Fio::FileFormat::Native3D },
#endif
        { "bmp", Fio::FileFormat::BMP },       { "png", Fio::FileFormat::PNG },
        { "obj", Fio::FileFormat::OBJ },       { "stl", Fio::FileFormat::STL },
    };

    Fio::FileIOManager mgr;
    for (const auto& c : cases)
    {
        const std::string lower = std::string("drawing.") + c.ext;
        const std::string upper = std::string("drawing.") + [&] {
            std::string s(c.ext);
            for (char& ch : s)
            {
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            }
            return s;
        }();
        EXPECT_EQ(mgr.detectFormat(lower.c_str()), c.expected) << "ext=" << c.ext;
        EXPECT_EQ(mgr.detectFormat(upper.c_str()), c.expected) << "ext(upper)=" << c.ext;
    }
}

TEST(FormatRegistryTest, EdgeCasePathsReturnUnknown)
{
    Fio::FileIOManager mgr;
    EXPECT_EQ(mgr.detectFormat(nullptr), Fio::FileFormat::Unknown);
    EXPECT_EQ(mgr.detectFormat(""), Fio::FileFormat::Unknown);
    EXPECT_EQ(mgr.detectFormat("no_extension"), Fio::FileFormat::Unknown);
    EXPECT_EQ(mgr.detectFormat("trailing_dot."), Fio::FileFormat::Unknown);
    EXPECT_EQ(mgr.detectFormat("archive.tar.gz"), Fio::FileFormat::Unknown);
    // 多点路径只看最后一个扩展名
    EXPECT_EQ(mgr.detectFormat("/tmp/a.b/drawing.dxf"), Fio::FileFormat::DXF);
}

TEST(FormatRegistryTest, SupportedImportExtensionsCoverRegistry)
{
    Fio::FileIOManager mgr;
    char buf[2048] = {};
    const size_t needed = mgr.supportedImportExtensions(buf, sizeof(buf));
    EXPECT_GT(needed, 1u);

    std::vector<const char*> exts = { "dxf", "plt", "hpgl", "svg", "svgz", "prt", "igs", "iges", "stp", "step", "pdf",
        "ai", "bmp", "png", "obj", "stl" };
#if FILEIO_NATIVE
    exts.push_back("apr");
    exts.push_back("apr3d");
#endif
    const std::string joined(buf);
    for (const char* ext : exts)
    {
        EXPECT_NE(joined.find(ext), std::string::npos) << "missing extension: " << ext;
    }
}

TEST(FileParserFactoryTest, EveryRegisteredFormatHasParser)
{
    auto& factory = Fio::FileParserFactory::instance();
    const Fio::FileFormat importable[] = { Fio::FileFormat::DXF, Fio::FileFormat::PLT, Fio::FileFormat::SVG,
        Fio::FileFormat::UG, Fio::FileFormat::STEP, Fio::FileFormat::PDF, Fio::FileFormat::AI,
        Fio::FileFormat::OBJ, Fio::FileFormat::STL,
#if FILEIO_NATIVE
        Fio::FileFormat::Native, Fio::FileFormat::Native3D
#endif
    };
    for (Fio::FileFormat f : importable)
    {
        EXPECT_TRUE(factory.hasParser(f)) << "format=" << static_cast<int>(f);
    }
    // 位图只做扩展名识别，没有解析器
    EXPECT_FALSE(factory.hasParser(Fio::FileFormat::BMP));
    EXPECT_FALSE(factory.hasParser(Fio::FileFormat::PNG));
    EXPECT_FALSE(factory.hasParser(Fio::FileFormat::Unknown));
}

TEST(FileParserFactoryTest, CreateDestroyReportsExpectedFormat)
{
    auto& factory = Fio::FileParserFactory::instance();
    const Fio::FileFormat importable[] = { Fio::FileFormat::DXF, Fio::FileFormat::PLT, Fio::FileFormat::SVG,
        Fio::FileFormat::UG, Fio::FileFormat::STEP, Fio::FileFormat::PDF, Fio::FileFormat::AI,
        Fio::FileFormat::OBJ, Fio::FileFormat::STL,
#if FILEIO_NATIVE
        Fio::FileFormat::Native, Fio::FileFormat::Native3D
#endif
    };

    for (Fio::FileFormat f : importable)
    {
        Fio::IFileParser* parser = factory.createParser(f);
        ASSERT_NE(parser, nullptr) << "format=" << static_cast<int>(f);
        EXPECT_EQ(parser->format(), f);

        char name[128] = {};
        const size_t len = parser->formatName(name, sizeof(name));
        EXPECT_GT(len, 0u) << "format=" << static_cast<int>(f);
        EXPECT_EQ(std::strlen(name), std::min(len, sizeof(name) - 1));

        size_t extCount = 0;
        parser->forEachSupportedExtension(
            [](const char* ext, void* ctx) {
                ASSERT_NE(ext, nullptr);
                ASSERT_GT(std::strlen(ext), 0u);
                ++*static_cast<size_t*>(ctx);
            },
            &extCount);
        EXPECT_GT(extCount, 0u) << "format=" << static_cast<int>(f);

        factory.destroyParser(parser);
    }
    EXPECT_EQ(factory.createParser(Fio::FileFormat::Unknown), nullptr);
}

// ============================================================================
// IGES（UG）参数布局
// ============================================================================

TEST(IgesParserTest, StandardAndLegacyLineParameterLayoutsAreDistinguished)
{
    const auto standardPath = pcTempPath("apr_iges_line_standard.igs");
    ASSERT_TRUE(pcWriteText(standardPath, pcMakeIges(110, { "110,1.,2.,0.,3.,4.,0.;" })));
    Fio::UgParser parser;
    Fio::FioParseResult standard = parser.parseToIR(standardPath.string().c_str());
    pcRemoveFile(standardPath);
    ASSERT_EQ(standard.entityCount, 1u);
    ASSERT_EQ(standard.entities[0].type, Fio::EntityType::Line);
    EXPECT_DOUBLE_EQ(standard.entities[0].line.x1, 1.0);
    EXPECT_DOUBLE_EQ(standard.entities[0].line.y1, 2.0);
    EXPECT_DOUBLE_EQ(standard.entities[0].line.x2, 3.0);
    EXPECT_DOUBLE_EQ(standard.entities[0].line.y2, 4.0);

    const auto legacyPath = pcTempPath("apr_iges_line_legacy.igs");
    ASSERT_TRUE(pcWriteText(legacyPath, pcMakeIges(110, { "110,0.,1.,2.,0.,3.,4.,0.;" })));
    const Fio::FioParseResult legacy = parser.parseToIR(legacyPath.string().c_str());
    pcRemoveFile(legacyPath);
    ASSERT_EQ(legacy.entityCount, 1u);
    ASSERT_EQ(legacy.entities[0].type, Fio::EntityType::Line);
    EXPECT_DOUBLE_EQ(legacy.entities[0].line.x1, 1.0);
    EXPECT_DOUBLE_EQ(legacy.entities[0].line.y1, 2.0);
    EXPECT_DOUBLE_EQ(legacy.entities[0].line.x2, 3.0);
    EXPECT_DOUBLE_EQ(legacy.entities[0].line.y2, 4.0);
}

TEST(IgesParserTest, StandardArcUsesCenterStartEndOrder)
{
    // IGES 100: ZT, XC, YC, X1, Y1, X2, Y2
    // 圆心(5,5)、起点(8,5)、终点(5,8)
    const auto path = pcTempPath("apr_iges_arc.igs");
    ASSERT_TRUE(pcWriteText(path, pcMakeIges(100, { "100,0.,5.,5.,8.,5.,5.,8.;" })));

    Fio::UgParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Arc);
    EXPECT_DOUBLE_EQ(e.arc.cx, 5.0);
    EXPECT_DOUBLE_EQ(e.arc.cy, 5.0);
    EXPECT_NEAR(e.arc.r, 3.0, 1e-12);
    EXPECT_NEAR(e.arc.sa, 0.0, 1e-12);
    EXPECT_NEAR(e.arc.ea, kPi / 2.0, 1e-12);
}

TEST(IgesParserTest, CoincidentArcEndpointsBecomeCircle)
{
    const auto path = pcTempPath("apr_iges_circle.igs");
    ASSERT_TRUE(pcWriteText(path, pcMakeIges(100, { "100,0.,2.,2.,7.,2.,7.,2.;" })));

    Fio::UgParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Circle);
    EXPECT_DOUBLE_EQ(e.circle.cx, 2.0);
    EXPECT_DOUBLE_EQ(e.circle.cy, 2.0);
    EXPECT_NEAR(e.circle.r, 5.0, 1e-12);
}

TEST(IgesParserTest, CopiousDataForm1ParsesXYPointPairs)
{
    // 106: IP=1（二维点对）, N=3, (0,0) (10,0) (10,5)
    const auto path = pcTempPath("apr_iges_106_form1.igs");
    ASSERT_TRUE(pcWriteText(path, pcMakeIges(106, { "106,1,3,0.,0.,10.,0.,10.,5.;" })));

    Fio::UgParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Polyline);
    EXPECT_EQ(e.vertexCount, 3u);

    const std::vector<double> v = pcReadDoubles(r, e);
    ASSERT_EQ(v.size(), 6u);
    EXPECT_DOUBLE_EQ(v[0], 0.0);
    EXPECT_DOUBLE_EQ(v[1], 0.0);
    EXPECT_DOUBLE_EQ(v[2], 10.0);
    EXPECT_DOUBLE_EQ(v[3], 0.0);
    EXPECT_DOUBLE_EQ(v[4], 10.0);
    EXPECT_DOUBLE_EQ(v[5], 5.0);
}

TEST(IgesParserTest, CopiousDataForm2ParsesXYZStride)
{
    // 106: IP=2（三维点）, N=2, (0,0,0) (10,7,5)，下游只取 X/Y
    const auto path = pcTempPath("apr_iges_106_form2.igs");
    ASSERT_TRUE(pcWriteText(path, pcMakeIges(106, { "106,2,2,0.,0.,0.,10.,7.,5.;" })));

    Fio::UgParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Polyline);
    EXPECT_EQ(e.vertexCount, 2u);

    const std::vector<double> v = pcReadDoubles(r, e);
    ASSERT_EQ(v.size(), 4u);
    EXPECT_DOUBLE_EQ(v[0], 0.0);
    EXPECT_DOUBLE_EQ(v[1], 0.0);
    EXPECT_DOUBLE_EQ(v[2], 10.0);
    EXPECT_DOUBLE_EQ(v[3], 7.0);
}

TEST(IgesParserTest, ParametersSplitAcrossLinesAreJoined)
{
    // 参数跨两条 P 记录：第二条是续行，仍属于同一个 106 图元
    const auto path = pcTempPath("apr_iges_multiline.igs");
    ASSERT_TRUE(pcWriteText(
        path, pcMakeIges(106, { "106,1,3,0.,0.,10.,", "0.,10.,5.;" })));

    Fio::UgParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Polyline);
    EXPECT_EQ(e.vertexCount, 3u);

    const std::vector<double> v = pcReadDoubles(r, e);
    ASSERT_EQ(v.size(), 6u);
    EXPECT_DOUBLE_EQ(v[2], 10.0);
    EXPECT_DOUBLE_EQ(v[4], 10.0);
    EXPECT_DOUBLE_EQ(v[5], 5.0);
}

TEST(IgesParserTest, UnsupportedEntityWarnsButKeepsSupportedOnes)
{
    // 110 直线 + 124（变换矩阵，不支持）
    std::string content;
    content += pcIgesLine("", 'S', 1);
    content += pcIgesLine("1H,,1H;,8HTEST,32HTEST,,,,2Hmm,1,0.01,13H20260816.01,2.0,2,2Hmm", 'G', 1);
    content += pcIgesLine("     110       1", 'D', 1);
    content += pcIgesLine("     110       0", 'D', 2);
    content += pcIgesLine("     124       2", 'D', 3);
    content += pcIgesLine("     124       0", 'D', 4);
    content += pcIgesLine("110,0.,0.,0.,5.,5.,0.;", 'P', 1);
    content += pcIgesLine("124,1,2,3;", 'P', 2);
    content += pcIgesLine("S      1G      1D      4P      2", 'T', 1);

    const auto path = pcTempPath("apr_iges_unsupported.igs");
    ASSERT_TRUE(pcWriteText(path, content));

    Fio::UgParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].type, Fio::EntityType::Line);
    EXPECT_GE(r.warningCount, 1u);
}

TEST(IgesParserTest, InvalidParameterPointerProducesNoEntity)
{
    std::string content;
    content += pcIgesLine("", 'S', 1);
    content += pcIgesLine("1H,,1H;,8HTEST,32HTEST,,,,2Hmm,1,0.01,13H20260816.01,2.0,2,2Hmm", 'G', 1);
    content += pcIgesLine("     110       9", 'D', 1);
    content += pcIgesLine("     110       0", 'D', 2);
    content += pcIgesLine("110,0.,0.,0.,5.,5.,0.;", 'P', 1);
    content += pcIgesLine("S      1G      1D      2P      1", 'T', 1);

    const auto path = pcTempPath("apr_iges_badptr.igs");
    ASSERT_TRUE(pcWriteText(path, content));

    Fio::UgParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    EXPECT_EQ(r.entityCount, 0u);
}

TEST(IgesParserTest, FileWithoutSupportedEntitiesFails)
{
    const auto path = pcTempPath("apr_iges_empty.igs");
    std::string content;
    content += pcIgesLine("", 'S', 1);
    content += pcIgesLine("1H,,1H;,8HTEST,32HTEST,,,,2Hmm", 'G', 1);
    content += pcIgesLine("S      1G      1", 'T', 1);
    ASSERT_TRUE(pcWriteText(path, content));

    Fio::UgParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    EXPECT_EQ(r.entityCount, 0u);
    EXPECT_EQ(r.entities, nullptr);
}

// ============================================================================
// STL（ASCII / 二进制）
// ============================================================================

TEST(StlParserTest, BinaryStlParsesTriangleAndNormal)
{
    const auto path = pcTempPath("apr_stl_binary.stl");
    ASSERT_TRUE(pcWriteBinary(path, pcMakeBinaryStl(0.0f, 0.0f, 1.0f)));

    Fio::StlParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_STREQ(r.sourceFormat, "STL");
    const Fio::EntityInfo& e = r.entities[0];
    EXPECT_EQ(e.type, Fio::EntityType::Mesh3D);
    EXPECT_EQ(e.meshTriCount, 1u);
    EXPECT_EQ(e.meshVertCount, 3u);
    ASSERT_EQ(e.extensionDataSize, 3u * 3u * sizeof(float) * 2u);

    const auto* f = reinterpret_cast<const float*>(r.extensionBlob.data + e.extensionDataOffset);
    EXPECT_FLOAT_EQ(f[3], 1.0f);   // 第二个顶点 x
    EXPECT_FLOAT_EQ(f[7], 1.0f);   // 第三个顶点 y
    EXPECT_FLOAT_EQ(f[11], 1.0f);  // 法线 z
}

TEST(StlParserTest, BinaryStlRecomputesZeroNormal)
{
    const auto path = pcTempPath("apr_stl_binary_zero_normal.stl");
    ASSERT_TRUE(pcWriteBinary(path, pcMakeBinaryStl(0.0f, 0.0f, 0.0f)));

    Fio::StlParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    const auto* f = reinterpret_cast<const float*>(r.extensionBlob.data + e.extensionDataOffset);
    // 零法线按顶点顺序重算，XY 平面三角形应得到 ±Z
    EXPECT_NEAR(std::fabs(f[11]), 1.0f, 1e-6f);
}

TEST(StlParserTest, AsciiStlExtraVertexIsSkipped)
{
    std::string stl = "solid t\n";
    stl += "facet normal 0 0 1\nouter loop\n";
    stl += "vertex 0 0 0\nvertex 1 0 0\nvertex 0 1 0\nvertex 5 5 5\n";
    stl += "endloop\nendfacet\nendsolid t\n";

    const auto path = pcTempPath("apr_stl_extra_vertex.stl");
    ASSERT_TRUE(pcWriteText(path, stl));

    Fio::StlParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].meshTriCount, 1u);
    EXPECT_EQ(r.entities[0].meshVertCount, 3u);
}

TEST(StlParserTest, TruncatedBinaryStlFailsWithoutCrash)
{
    std::vector<uint8_t> data = pcMakeBinaryStl(0.0f, 0.0f, 1.0f);
    // 头部声明 1 个三角形，但截掉三角形数据 → 长度对不上，ASCII 分支也找不到 facet
    data.resize(120);

    const auto path = pcTempPath("apr_stl_truncated.stl");
    ASSERT_TRUE(pcWriteBinary(path, data));

    Fio::StlParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    EXPECT_EQ(r.entityCount, 0u);
}

// ============================================================================
// OBJ
// ============================================================================

TEST(ObjParserTest, CrlfAndCommentsAreHandled)
{
    std::string obj;
    obj += "# comment line\r\n";
    obj += "v 0 0 0\r\nv 1 0 0\r\nv 0 1 0\r\n";
    obj += "f 1 2 3 # trailing comment\r\n";

    const auto path = pcTempPath("apr_obj_crlf.obj");
    ASSERT_TRUE(pcWriteText(path, obj));

    Fio::ObjParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].meshTriCount, 1u);
}

TEST(ObjParserTest, TexcoordIsIgnoredWithWarning)
{
    std::string obj;
    obj += "v 0 0 0\nv 1 0 0\nv 0 1 0\n";
    obj += "vt 0 0\n";
    obj += "f 1/1 2/1 3/1\n";

    const auto path = pcTempPath("apr_obj_vt.obj");
    ASSERT_TRUE(pcWriteText(path, obj));

    Fio::ObjParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].meshTriCount, 1u);
    EXPECT_GE(r.warningCount, 1u);
}

TEST(ObjParserTest, GroupWithoutObjectCreatesTopLevelGroup)
{
    std::string obj;
    obj += "g Cut\n";
    obj += "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";

    const auto path = pcTempPath("apr_obj_group_only.obj");
    ASSERT_TRUE(pcWriteText(path, obj));

    Fio::ObjParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    ASSERT_EQ(r.groupCount, 1u);
    EXPECT_STREQ(r.groups[0].name, "Cut");
    EXPECT_EQ(r.groups[0].parentSourceId, 0u);
    EXPECT_EQ(r.entities[0].groupSourceId, r.groups[0].sourceId);
}

TEST(ObjParserTest, DegenerateFaceIsSkippedWithWarning)
{
    std::string obj;
    obj += "v 0 0 0\nv 1 0 0\nv 0 1 0\n";
    obj += "f 1 2\n";
    obj += "f 1 2 3\n";

    const auto path = pcTempPath("apr_obj_degenerate.obj");
    ASSERT_TRUE(pcWriteText(path, obj));

    Fio::ObjParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.string().c_str());
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].meshTriCount, 1u);
    EXPECT_GE(r.warningCount, 1u);
}

// ============================================================================
// PLT / HPGL
// ============================================================================

namespace
{
    bool importPlt(const std::filesystem::path& path, Fio::FioParseResult& out)
    {
        Fio::FileIOManager mgr;
        char err[512] = {};
        return mgr.importToIR(path.string().c_str(), Fio::FileFormat::PLT, &out, err, sizeof(err));
    }
}  // namespace

TEST(PltParserTest, RelativeMovesBuildPolyline)
{
    // HPGL 单位 40 plu/mm → 0.025 mm/plu
    const auto path = pcTempPath("apr_plt_relative.plt");
    ASSERT_TRUE(pcWriteText(path, "IN;SP1;\nPU;PA10,10;PD;PR100,0;PR0,50;\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importPlt(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Polyline);
    EXPECT_EQ(e.vertexCount, 3u);

    const std::vector<double> v = pcReadDoubles(r, e);
    ASSERT_EQ(v.size(), 6u);
    EXPECT_NEAR(v[0], 0.25, 1e-9);
    EXPECT_NEAR(v[1], 0.25, 1e-9);
    EXPECT_NEAR(v[2], 2.75, 1e-9);
    EXPECT_NEAR(v[3], 0.25, 1e-9);
    EXPECT_NEAR(v[4], 2.75, 1e-9);
    EXPECT_NEAR(v[5], 1.5, 1e-9);
}

TEST(PltParserTest, ClosedPolylineBecomesPolygon)
{
    const auto path = pcTempPath("apr_plt_closed.plt");
    ASSERT_TRUE(pcWriteText(path, "IN;SP1;\nPU;PA0,0;PD;PA10,0;PA10,10;PA0,0;\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importPlt(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].type, Fio::EntityType::Polygon);
    EXPECT_EQ(r.entities[0].vertexCount, 4u);
}

TEST(PltParserTest, CircleCommandProducesCircle)
{
    const auto path = pcTempPath("apr_plt_circle.plt");
    ASSERT_TRUE(pcWriteText(path, "IN;SP1;\nPU;PA50,50;PD;CI10;\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importPlt(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Circle);
    EXPECT_NEAR(e.circle.cx, 1.25, 1e-9);
    EXPECT_NEAR(e.circle.cy, 1.25, 1e-9);
    EXPECT_NEAR(e.circle.r, 0.25, 1e-9);
}

TEST(PltParserTest, ArcCommandProducesArcWithAngles)
{
    const auto path = pcTempPath("apr_plt_arc.plt");
    ASSERT_TRUE(pcWriteText(path, "IN;SP1;\nPU;PA100,0;PD;AA0,0,90;\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importPlt(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Arc);
    EXPECT_NEAR(e.arc.cx, 0.0, 1e-9);
    EXPECT_NEAR(e.arc.cy, 0.0, 1e-9);
    EXPECT_NEAR(e.arc.r, 2.5, 1e-9);
    EXPECT_NEAR(e.arc.sa, 0.0, 1e-9);
    EXPECT_NEAR(e.arc.ea, kPi / 2.0, 1e-9);
}

TEST(PltParserTest, CommandSplitAcrossLinesIsBuffered)
{
    const auto path = pcTempPath("apr_plt_multiline.plt");
    ASSERT_TRUE(pcWriteText(path, "IN;SP1;\nPU;PA0,0;PD;PA100,\n100;\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importPlt(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].type, Fio::EntityType::Polyline);
    EXPECT_EQ(r.entities[0].vertexCount, 2u);
}

TEST(PltParserTest, BinaryContentIsRejected)
{
    const auto path = pcTempPath("apr_plt_binary.plt");
    std::string binary("IN;SP1;");
    binary.push_back('\0');
    binary += "PU;PA0,0;PD;PA10,10;";
    ASSERT_TRUE(pcWriteText(path, binary));

    Fio::FioParseResult r{};
    EXPECT_FALSE(importPlt(path, r));
    pcRemoveFile(path);
    EXPECT_EQ(r.entityCount, 0u);
}

// ============================================================================
// SVG
// ============================================================================

namespace
{
    bool importSvg(const std::filesystem::path& path, Fio::FioParseResult& out, bool fillAsOutline = true)
    {
        Fio::FileIOManager mgr;
        mgr.setSvgImportFillAsOutline(fillAsOutline);
        char err[512] = {};
        return mgr.importToIR(path.string().c_str(), Fio::FileFormat::SVG, &out, err, sizeof(err));
    }
}  // namespace

TEST(SvgParserTest, PolylinePathBecomesCompositeEntity)
{
    const auto path = pcTempPath("apr_svg_polyline.svg");
    ASSERT_TRUE(pcWriteText(path,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">\n"
        "<path fill=\"none\" stroke=\"#000000\" d=\"M0,0 L10,0 L10,10\"/>\n"
        "</svg>\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importSvg(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::SmartLine);
    EXPECT_EQ(e.vertexCount, 2u);
    EXPECT_EQ(e.extensionDataSize, 2u * Fio::kSmartSegStride * sizeof(double));

    const std::vector<double> seg = pcReadDoubles(r, e);
    ASSERT_EQ(seg.size(), 2u * Fio::kSmartSegStride);
    // 第 1 段：直线 (0,0) → (10,0)
    EXPECT_DOUBLE_EQ(seg[0], static_cast<double>(static_cast<int>(Fio::SmartSegKind::Line)));
    EXPECT_DOUBLE_EQ(seg[1], 0.0);
    EXPECT_DOUBLE_EQ(seg[2], 0.0);
    EXPECT_DOUBLE_EQ(seg[3], 10.0);
    EXPECT_DOUBLE_EQ(seg[4], 0.0);
    // 第 2 段：直线 (10,0) → (10,-10)，Y 轴已翻转为向上
    EXPECT_DOUBLE_EQ(seg[9], static_cast<double>(static_cast<int>(Fio::SmartSegKind::Line)));
    EXPECT_DOUBLE_EQ(seg[10], 10.0);
    EXPECT_DOUBLE_EQ(seg[11], 0.0);
    EXPECT_DOUBLE_EQ(seg[12], 10.0);
    EXPECT_DOUBLE_EQ(seg[13], -10.0);
}

TEST(SvgParserTest, MultipleSubpathsProduceMultipleEntities)
{
    const auto path = pcTempPath("apr_svg_subpaths.svg");
    ASSERT_TRUE(pcWriteText(path,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">\n"
        "<path fill=\"none\" stroke=\"#000000\" d=\"M0,0 L10,0 M20,0 L30,0\"/>\n"
        "</svg>\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importSvg(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 2u);
    EXPECT_EQ(r.entities[0].type, Fio::EntityType::Line);
    EXPECT_EQ(r.entities[1].type, Fio::EntityType::Line);
}

TEST(SvgParserTest, FillOnlyShapeHonoursImportOption)
{
    const auto path = pcTempPath("apr_svg_fill_only.svg");
    ASSERT_TRUE(pcWriteText(path,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">\n"
        "<rect x=\"0\" y=\"0\" width=\"10\" height=\"10\" fill=\"#ff0000\"/>\n"
        "</svg>\n"));

    Fio::FioParseResult withFill{};
    ASSERT_TRUE(importSvg(path, withFill, true));
    EXPECT_GE(withFill.entityCount, 1u);

    Fio::FioParseResult withoutFill{};
    EXPECT_FALSE(importSvg(path, withoutFill, false));
    EXPECT_EQ(withoutFill.entityCount, 0u);

    pcRemoveFile(path);
}

TEST(SvgParserTest, TextElementBecomesTextEntity)
{
    const auto path = pcTempPath("apr_svg_text.svg");
    ASSERT_TRUE(pcWriteText(path,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">\n"
        "<text x=\"10\" y=\"20\" font-size=\"12\" fill=\"#ff0000\">Hi<tspan>!</tspan></text>\n"
        "</svg>\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importSvg(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Text);
    EXPECT_STREQ(e.text.text, "Hi!");
    EXPECT_DOUBLE_EQ(e.text.x, 10.0);
    EXPECT_DOUBLE_EQ(e.text.y, -20.0);  // SVG Y 向下 → 系统 Y 向上
    EXPECT_DOUBLE_EQ(e.text.h, 12.0);
}

TEST(SvgParserTest, ExternalImageIsSkippedWithWarning)
{
    const auto path = pcTempPath("apr_svg_image.svg");
    ASSERT_TRUE(pcWriteText(path,
        "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" "
        "viewBox=\"0 0 100 100\">\n"
        "<image x=\"0\" y=\"0\" width=\"10\" height=\"10\" xlink:href=\"http://example.com/a.png\"/>\n"
        "<path fill=\"none\" stroke=\"#000000\" d=\"M0,0 L10,0\"/>\n"
        "</svg>\n"));

    Fio::FioParseResult r{};
    ASSERT_TRUE(importSvg(path, r));
    pcRemoveFile(path);

    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_GE(r.warningCount, 1u);
}

// ============================================================================
// DXF 基础回归（其余 DXF 专项见 DxfEntityTests / DxfBlockTests）
// ============================================================================

TEST(DxfParserTest, ArcStartEndAnglesSurviveImport)
{
    const std::string dxf = DxfTest::writeDxf("apr_dxf_arc_angles.dxf", "",
        "0\nARC\n8\n0\n10\n0.0\n20\n0.0\n30\n0.0\n40\n10.0\n50\n350.0\n51\n10.0\n");
    ASSERT_FALSE(dxf.empty());

    Fio::FileIOManager mgr;
    Fio::FioParseResult r{};
    char err[512] = {};
    ASSERT_TRUE(mgr.importToIR(dxf.c_str(), Fio::FileFormat::DXF, &r, err, sizeof(err))) << err;
    DxfTest::removeFile(dxf);

    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Arc);
    EXPECT_NEAR(e.arc.r, 10.0, 1e-9);
    EXPECT_NEAR(e.arc.sa, 350.0 * kPi / 180.0, 1e-9);
    EXPECT_NEAR(e.arc.ea, 10.0 * kPi / 180.0, 1e-9);
    // 跨 0° 的弧：ea < sa 是合法的 IR 表达，由消费侧规整
    EXPECT_LT(e.arc.ea, e.arc.sa);
}

// ============================================================================
// STEP（先止血：保留注册，但明确返回“未实现”失败原因）
// ============================================================================

TEST(StepParserTest, KeepsRegistrationButFailsWithExplicitNotImplemented)
{
    // 注册必须保留：UI / canImport 仍能识别 .stp/.step
    ASSERT_TRUE(Fio::FileParserFactory::instance().hasParser(Fio::FileFormat::STEP));

    const auto path = pcTempPath("apr_step_not_implemented.step");
    ASSERT_TRUE(pcWriteText(path,
        "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION((''),'2;1');\nENDSEC;\nDATA;\nENDSEC;\nEND-ISO-10303-21;\n"));

    Fio::FileIOManager mgr;
    Fio::FioParseResult r{};
    char err[512] = {};
    const bool ok = mgr.importToIR(path.string().c_str(), Fio::FileFormat::STEP, &r, err, sizeof(err));
    pcRemoveFile(path);

    EXPECT_FALSE(ok);
    EXPECT_EQ(r.entityCount, 0u);
    EXPECT_NE(std::string(err).find("STEP import is not implemented"), std::string::npos) << "err=" << err;
}
