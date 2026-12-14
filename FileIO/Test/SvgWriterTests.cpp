// SvgWriter：IR → SVG 的基本映射（不依赖 Engine）。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/Writers/SvgWriter.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    std::string svgTempPath(const char* fileName)
    {
        return (std::filesystem::temp_directory_path() / fileName).string();
    }

    std::string svgReadAll(const std::string& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in.good())
        {
            return {};
        }
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    void appendDoubles(std::vector<uint8_t>& blob, const std::vector<double>& values, uint32_t& offset, uint32_t& size)
    {
        offset = static_cast<uint32_t>(blob.size());
        for (const double v : values)
        {
            const auto* bytes = reinterpret_cast<const uint8_t*>(&v);
            blob.insert(blob.end(), bytes, bytes + sizeof(v));
        }
        size = static_cast<uint32_t>(blob.size()) - offset;
    }
}  // namespace

TEST(SvgWriterTest, WritesPolylineAndCircleFromIr)
{
    std::vector<Fio::EntityInfo> entities(2);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Line;
    entities[0].layerSourceId = 1;
    entities[0].line = { 0.0, 0.0, 10.0, 0.0 };

    entities[1].sourceId = 2;
    entities[1].type = Fio::EntityType::Circle;
    entities[1].circle = { 5.0, 5.0, 2.0 };

    const std::vector<Fio::IrLayerInfo> layers = { DxfTest::makeLayer(1, "CUT", 0xFF123456) };
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    Fio::SvgWriter writer;
    char err[512] = {};
    const std::string path = svgTempPath("svg_writer_ir.svg");
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    const std::string text = svgReadAll(path);
    EXPECT_NE(text.find("<polyline"), std::string::npos);
    EXPECT_NE(text.find("<circle"), std::string::npos);
    EXPECT_NE(text.find("#123456"), std::string::npos) << "ByLayer 颜色没有从图层表取";

    DxfTest::removeFile(path);
}

TEST(SvgWriterTest, PolygonWithBulgeBecomesArcPath)
{
    std::vector<uint8_t> blob;
    std::vector<Fio::EntityInfo> entities(1);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Polygon;
    entities[0].vertexCount = 2;
    appendDoubles(blob, { 0.0, 0.0, 10.0, 0.0 }, entities[0].extensionDataOffset, entities[0].extensionDataSize);
    appendDoubles(blob, { 1.0, 0.0 }, entities[0].bulgeDataOffset, entities[0].bulgeDataSize);

    std::vector<Fio::IrLayerInfo> layers;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    Fio::SvgWriter writer;
    char err[512] = {};
    const std::string path = svgTempPath("svg_writer_bulge.svg");
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    const std::string text = svgReadAll(path);
    EXPECT_NE(text.find("<path"), std::string::npos);
    EXPECT_NE(text.find(" A "), std::string::npos) << "bulge 段没有写成圆弧命令";

    DxfTest::removeFile(path);
}

TEST(SvgWriterTest, EmptyDocumentIsRejected)
{
    Fio::SvgWriter writer;
    Fio::FioExportDocument doc{};
    char err[512] = {};
    EXPECT_FALSE(writer.writeDocument("empty.svg", doc, err, sizeof(err)));
    EXPECT_NE(std::string(err).find("No entities"), std::string::npos) << err;
}
