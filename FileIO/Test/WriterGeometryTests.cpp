// DXF / SVG / PLT 写出器的几何映射与失败路径测试。
// UG/IGES 的往返测试另置，避免与其解析细节耦合。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/FileParserFactory.h"
#include "FileIO/FileWriterFactory.h"
#include "FileIO/IFileExportWriter.h"
#include "FileIO/IFileParser.h"
#include "FileIO/Writers/DxfFileWriter.h"
#include "FileIO/Writers/PltWriter.h"
#include "FileIO/Writers/SvgWriter.h"
#include "FileIO/Writers/UgWriter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
    constexpr double kGeometryPi = 3.14159265358979323846;

    std::string geometryTempPath(const std::string& name)
    {
        return (std::filesystem::temp_directory_path() / name).string();
    }

    std::string readText(const std::string& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in)
        {
            return {};
        }
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    void appendGeometryDoubles(std::vector<uint8_t>& blob, const std::vector<double>& values, uint32_t& offset, uint32_t& size)
    {
        offset = static_cast<uint32_t>(blob.size());
        for (double value : values)
        {
            const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
            blob.insert(blob.end(), bytes, bytes + sizeof(value));
        }
        size = static_cast<uint32_t>(blob.size()) - offset;
    }

    Fio::EntityInfo makePolygon(uint64_t id, bool closed, uint32_t vertexCount, uint32_t layer = 0)
    {
        Fio::EntityInfo entity{};
        entity.sourceId = id;
        entity.layerSourceId = layer;
        entity.type = closed ? Fio::EntityType::Polygon : Fio::EntityType::Polyline;
        entity.vertexCount = vertexCount;
        return entity;
    }

    Fio::EntityInfo makeText(uint64_t id, const char* text, double height = 2.5)
    {
        Fio::EntityInfo entity{};
        entity.sourceId = id;
        entity.type = Fio::EntityType::Text;
        entity.text.x = 1.0;
        entity.text.y = 2.0;
        entity.text.h = height;
        entity.text.a = 0.25;
        std::strncpy(entity.text.text, text, sizeof(entity.text.text) - 1);
        return entity;
    }

    template <typename Writer>
    void expectInvalidPathAndEmptyDocumentRejected()
    {
        Writer writer;
        Fio::FioExportDocument document{};
        char error[128] = {};
        EXPECT_FALSE(writer.writeDocument(nullptr, document, error, sizeof(error)));
        EXPECT_NE(std::strlen(error), 0u);
        error[0] = '\0';
        EXPECT_FALSE(writer.writeDocument("", document, error, sizeof(error)));
        EXPECT_NE(std::strlen(error), 0u);

        const auto line = DxfTest::makeLineEntity(1, 0, 0, 0, 1, 1);
        document.entityCount = 1;
        document.entities = nullptr;
        EXPECT_FALSE(writer.writeDocument("unused.out", document, error, sizeof(error)));
        document.entities = &line;
        document.entityCount = 0;
        EXPECT_FALSE(writer.writeDocument("unused.out", document, error, sizeof(error)));
    }

    template <typename Writer>
    void expectUnsupportedOnlyDocumentRejected(const std::string& path)
    {
        Fio::EntityInfo image{};
        image.sourceId = 1;
        image.type = Fio::EntityType::Image;
        const std::vector<Fio::EntityInfo> entities = { image };
        std::vector<uint8_t> blob;
        const auto document = DxfTest::makeExportDoc(entities, {}, blob);

        Writer writer;
        char error[256] = {};
        EXPECT_FALSE(writer.writeDocument(path.c_str(), document, error, sizeof(error)));
        EXPECT_NE(std::string(error).find("No supported entities"), std::string::npos) << error;
    }
}  // namespace

TEST(WriterFailureContractTest, InvalidPathsAndEmptyIrAreRejectedByAllWriters)
{
    expectInvalidPathAndEmptyDocumentRejected<Fio::DxfFileWriter>();
    expectInvalidPathAndEmptyDocumentRejected<Fio::SvgWriter>();
    expectInvalidPathAndEmptyDocumentRejected<Fio::PltWriter>();
    expectInvalidPathAndEmptyDocumentRejected<Fio::UgWriter>();
}

TEST(WriterFailureContractTest, UnsupportedOnlyDocumentsAreRejected)
{
    expectUnsupportedOnlyDocumentRejected<Fio::DxfFileWriter>(geometryTempPath("apr_unsupported_dxf.dxf"));
    expectUnsupportedOnlyDocumentRejected<Fio::SvgWriter>(geometryTempPath("apr_unsupported_svg.svg"));
    expectUnsupportedOnlyDocumentRejected<Fio::PltWriter>(geometryTempPath("apr_unsupported_plt.plt"));
    expectUnsupportedOnlyDocumentRejected<Fio::UgWriter>(geometryTempPath("apr_unsupported_ug.igs"));
}

TEST(WriterFailureContractTest, UnwritableOutputPathReportsOpenFailure)
{
    const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 0, 0, 0, 1, 1) };
    std::vector<uint8_t> blob;
    const auto document = DxfTest::makeExportDoc(entities, {}, blob);
    const std::string path = geometryTempPath("apr_missing_directory/output.dxf");
    std::filesystem::remove_all(std::filesystem::path(path).parent_path());

    Fio::DxfFileWriter writer;
    char error[256] = {};
    EXPECT_FALSE(writer.writeDocument(path.c_str(), document, error, sizeof(error)));
    EXPECT_NE(std::string(error).find("Cannot open file"), std::string::npos) << error;
}

TEST(DxfWriterGeometryTest, PointArcEllipseAndTextRoundTripThroughParser)
{
    std::vector<Fio::EntityInfo> entities(4);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Point;
    entities[0].line = { 4.0, 5.0, 0, 0 };

    entities[1].sourceId = 2;
    entities[1].type = Fio::EntityType::Arc;
    entities[1].arc = { 10.0, 20.0, 6.0, 0.25, 2.0 };

    entities[2].sourceId = 3;
    entities[2].type = Fio::EntityType::Ellipse;
    entities[2].ellipse = { 2.0, 3.0, 8.0, 2.5, 0.4, 0.0, 2.0 * kGeometryPi };

    entities[3] = makeText(4, "line one\nline two");

    std::vector<uint8_t> blob;
    const auto document = DxfTest::makeExportDoc(entities, {}, blob);
    const std::string path = geometryTempPath("apr_dxf_geometry.dxf");
    Fio::DxfFileWriter writer;
    char error[512] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), document, error, sizeof(error))) << error;

    Fio::IFileParser* parser = Fio::FileParserFactory::instance().createParser(Fio::FileFormat::DXF);
    ASSERT_NE(parser, nullptr);
    const Fio::FioParseResult result = parser->parseToIR(path.c_str());
    ASSERT_EQ(result.entityCount, 4u);
    EXPECT_EQ(result.entities[0].type, Fio::EntityType::Point);
    EXPECT_DOUBLE_EQ(result.entities[0].line.x1, 4.0);
    EXPECT_DOUBLE_EQ(result.entities[0].line.y1, 5.0);
    EXPECT_EQ(result.entities[1].type, Fio::EntityType::Arc);
    EXPECT_NEAR(result.entities[1].arc.r, 6.0, 1e-9);
    EXPECT_NEAR(result.entities[2].ellipse.rx, 8.0, 1e-9);
    EXPECT_NEAR(result.entities[2].ellipse.ry, 2.5, 1e-9);
    EXPECT_EQ(result.entities[3].type, Fio::EntityType::Text);
    EXPECT_STREQ(result.entities[3].text.text, "line one line two");
    Fio::FileParserFactory::instance().destroyParser(parser);
    DxfTest::removeFile(path);
}

TEST(DxfWriterGeometryTest, PolygonBulgesAndInvalidBlobOffsetsAreChecked)
{
    std::vector<Fio::EntityInfo> entities(2);
    entities[0] = makePolygon(1, true, 3);
    entities[1] = makePolygon(2, false, 2);
    entities[1].extensionDataOffset = 100000;
    entities[1].extensionDataSize = 16;

    std::vector<uint8_t> blob;
    appendGeometryDoubles(blob, { 0, 0, 10, 0, 10, 10 }, entities[0].extensionDataOffset, entities[0].extensionDataSize);
    appendGeometryDoubles(blob, { 0.25, 0.0, 0.0 }, entities[0].bulgeDataOffset, entities[0].bulgeDataSize);
    const auto document = DxfTest::makeExportDoc(entities, {}, blob);
    const std::string path = geometryTempPath("apr_dxf_polygon_valid_blob.dxf");

    Fio::DxfFileWriter writer;
    char error[512] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), document, error, sizeof(error))) << error;
    const std::string dxf = readText(path);
    EXPECT_NE(dxf.find("LWPOLYLINE"), std::string::npos);
    EXPECT_NE(dxf.find("42\n0.25"), std::string::npos);
    DxfTest::removeFile(path);

    entities[1].extensionDataOffset = 100000;
    entities[1].extensionDataSize = 16;
    entities[0].extensionDataSize = 1;  // 不足一个 double，两个实体均应跳过
    const std::string invalidPath = geometryTempPath("apr_dxf_only_invalid_blob.dxf");
    ASSERT_FALSE(writer.writeDocument(invalidPath.c_str(), document, error, sizeof(error)));
    EXPECT_NE(std::string(error).find("No supported entities"), std::string::npos) << error;
    DxfTest::removeFile(invalidPath);
}

TEST(DxfWriterGeometryTest, BezierNurbsAndSmartLineProduceSampledGeometry)
{
    std::vector<Fio::EntityInfo> entities(3);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Bezier;
    entities[0].line = { 0, 0, 0, 0 };
    entities[0].bezier = { 1, 2, 3, 4, 5, 6 };

    entities[1].sourceId = 2;
    entities[1].type = Fio::EntityType::Nurbs;
    entities[1].nurbsDegree = 1;
    entities[1].nurbsCtrlPtCount = 2;
    entities[1].nurbsKnotCount = 4;

    entities[2].sourceId = 3;
    entities[2].type = Fio::EntityType::SmartLine;

    std::vector<double> nurbs = { 0, 0, 10, 0, 0, 0, 1, 1, 1, 1 };
    std::vector<double> smart(9, 0.0);
    smart[0] = static_cast<double>(Fio::SmartSegKind::Line);
    smart[1] = 20;
    smart[2] = 20;
    smart[3] = 30;
    smart[4] = 20;

    std::vector<uint8_t> blob;
    appendGeometryDoubles(blob, nurbs, entities[1].extensionDataOffset, entities[1].extensionDataSize);
    appendGeometryDoubles(blob, smart, entities[2].extensionDataOffset, entities[2].extensionDataSize);
    const auto document = DxfTest::makeExportDoc(entities, {}, blob);
    const std::string path = geometryTempPath("apr_dxf_curves.dxf");
    Fio::DxfFileWriter writer;
    char error[512] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), document, error, sizeof(error))) << error;

    const std::string dxf = readText(path);
    EXPECT_EQ(std::count(dxf.begin(), dxf.end(), '\n') > 100, true);
    EXPECT_NE(dxf.find("11\n30"), std::string::npos);
    DxfTest::removeFile(path);

    std::vector<Fio::EntityInfo> invalidNurbs(1, entities[1]);
    invalidNurbs[0].nurbsKnotCount = 1;
    const auto invalidDocument = DxfTest::makeExportDoc(invalidNurbs, {}, blob);
    const std::string invalidNurbsPath = geometryTempPath("apr_dxf_invalid_nurbs.dxf");
    EXPECT_FALSE(writer.writeDocument(invalidNurbsPath.c_str(), invalidDocument, error, sizeof(error)));
    EXPECT_NE(std::string(error).find("No supported entities"), std::string::npos) << error;
    DxfTest::removeFile(invalidNurbsPath);
}

TEST(DxfWriterGeometryTest, InvalidTextIsSkippedAndDoesNotReportSuccessAlone)
{
    std::vector<Fio::EntityInfo> entities = { makeText(1, "valid", 0.0), makeText(2, "") };
    std::vector<uint8_t> blob;
    const auto document = DxfTest::makeExportDoc(entities, {}, blob);
    const std::string path = geometryTempPath("apr_dxf_invalid_text.dxf");
    Fio::DxfFileWriter writer;
    char error[256] = {};
    EXPECT_FALSE(writer.writeDocument(path.c_str(), document, error, sizeof(error)));
    EXPECT_NE(std::string(error).find("No supported entities"), std::string::npos);
    DxfTest::removeFile(path);
}

TEST(SvgWriterGeometryTest, AllInlineCurvesAndTextUnsupportedAreHandled)
{
    std::vector<Fio::EntityInfo> entities(5);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Arc;
    entities[0].arc = { 0, 0, 5, 0, kGeometryPi };
    entities[1].sourceId = 2;
    entities[1].type = Fio::EntityType::Ellipse;
    entities[1].ellipse = { 0, 0, 8, 3, 0.2, 0, 2 * kGeometryPi };
    entities[2].sourceId = 3;
    entities[2].type = Fio::EntityType::Bezier;
    entities[2].line = { 0, 0, 0, 0 };
    entities[2].bezier = { 1, 1, 2, 2, 3, 3 };
    entities[3].sourceId = 4;
    entities[3].type = Fio::EntityType::Bezier2;
    entities[3].line = { 0, 0, 0, 0 };
    entities[3].bezier2 = { 1, 1, 2, 2 };
    entities[4] = makeText(5, "not exported by SVG");

    std::vector<uint8_t> blob;
    const auto document = DxfTest::makeExportDoc(entities, {}, blob);
    const std::string path = geometryTempPath("apr_svg_curves.svg");
    Fio::SvgWriter writer;
    char error[512] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), document, error, sizeof(error))) << error;
    const std::string svg = readText(path);
    EXPECT_NE(svg.find("<path"), std::string::npos);
    EXPECT_NE(svg.find("<ellipse"), std::string::npos);
    EXPECT_EQ(svg.find("<text"), std::string::npos);
    DxfTest::removeFile(path);
}

TEST(WriterFailureContractTest, InvalidComplexGeometryDoesNotReportSuccess)
{
    Fio::EntityInfo nurbs{};
    nurbs.sourceId = 1;
    nurbs.type = Fio::EntityType::Nurbs;
    nurbs.nurbsDegree = 3;
    nurbs.nurbsCtrlPtCount = 4;
    nurbs.nurbsKnotCount = 8;
    nurbs.extensionDataOffset = 0;
    nurbs.extensionDataSize = 8;

    Fio::EntityInfo smart{};
    smart.sourceId = 2;
    smart.type = Fio::EntityType::SmartLine;
    smart.extensionDataOffset = 0;
    smart.extensionDataSize = 8;

    Fio::EntityInfo polyline = makePolygon(3, false, 4);
    polyline.extensionDataOffset = 0;
    polyline.extensionDataSize = 2 * sizeof(double);

    const std::vector<Fio::EntityInfo> entities = { nurbs, smart, polyline };
    std::vector<uint8_t> blob(64, 0);
    const auto document = DxfTest::makeExportDoc(entities, {}, blob);

    Fio::FileWriterFactory::instance().initDefaults();
    const std::vector<std::pair<Fio::FileFormat, std::string>> cases = {
        { Fio::FileFormat::DXF, geometryTempPath("apr_invalid_complex.dxf") },
        { Fio::FileFormat::SVG, geometryTempPath("apr_invalid_complex.svg") },
        { Fio::FileFormat::PLT, geometryTempPath("apr_invalid_complex.plt") },
        { Fio::FileFormat::UG, geometryTempPath("apr_invalid_complex.igs") },
    };

    for (const auto& [format, path] : cases)
    {
        Fio::IFileWriter* writer = Fio::FileWriterFactory::instance().createWriter(format);
        ASSERT_NE(writer, nullptr);
        auto* exportWriter = dynamic_cast<Fio::IFileExportWriter*>(writer);
        ASSERT_NE(exportWriter, nullptr);
        char error[256] = {};
        EXPECT_FALSE(exportWriter->writeDocument(path.c_str(), document, error, sizeof(error)))
            << "format=" << static_cast<int>(format) << " path=" << path;
        Fio::FileWriterFactory::instance().destroyWriter(writer);
        DxfTest::removeFile(path);
    }
}

TEST(PltWriterGeometryTest, ArcEllipsePolylineBezierAndSmartLineAreExported)
{
    std::vector<Fio::EntityInfo> entities(5);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Arc;
    entities[0].arc = { 0, 0, 5, 0, kGeometryPi / 2 };
    entities[1].sourceId = 2;
    entities[1].type = Fio::EntityType::Ellipse;
    entities[1].ellipse = { 0, 0, 8, 3, 0, 0, 2 * kGeometryPi };
    entities[2] = makePolygon(3, false, 3);
    entities[3].sourceId = 4;
    entities[3].type = Fio::EntityType::Bezier;
    entities[3].line = { 0, 0, 0, 0 };
    entities[3].bezier = { 1, 1, 2, 2, 3, 3 };
    entities[4].sourceId = 5;
    entities[4].type = Fio::EntityType::SmartLine;

    std::vector<uint8_t> blob;
    appendGeometryDoubles(blob, { 0, 0, 10, 0, 10, 10 }, entities[2].extensionDataOffset, entities[2].extensionDataSize);
    std::vector<double> smart(9, 0.0);
    smart[0] = static_cast<double>(Fio::SmartSegKind::Line);
    smart[1] = 1;
    smart[2] = 1;
    smart[3] = 2;
    smart[4] = 2;
    appendGeometryDoubles(blob, smart, entities[4].extensionDataOffset, entities[4].extensionDataSize);

    const auto document = DxfTest::makeExportDoc(entities, {}, blob);
    const std::string path = geometryTempPath("apr_plt_geometry.plt");
    Fio::PltWriter writer;
    char error[512] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), document, error, sizeof(error))) << error;
    const std::string plt = readText(path);
    EXPECT_NE(plt.find("AA"), std::string::npos);
    EXPECT_NE(plt.find("PU"), std::string::npos);
    EXPECT_NE(plt.find("PD"), std::string::npos);
    EXPECT_NE(plt.find("SP0"), std::string::npos);
    DxfTest::removeFile(path);
}
