// DXF → Engine2D 的集成往返测试（依赖 Engine2D，FILEIO_NATIVE=OFF 时不构建）。
//
// 从 DxfEncodingRoundTripTests 拆出来：纯 FileIO 的编码/图层用例已改为 IR 输入，
// 不再链接 Engine；这条用例要跑真实导入链路 + 轮廓填充，本质上属于 Engine2D 集成。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/Parsers/DxfParser.h"
#include "FileIO/Writers/DxfFileWriter.h"

#include "Engine2D/Algorithm/EntityContourFiller.h"
#include "Engine2D/Geometry/Geo2DOffset.h"
#include "Engine2D/Import/Fio2DEntityConverter.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace DxfEngineRoundTrip
{
    std::string tempPath(const char* fileName)
    {
        return (std::filesystem::temp_directory_path() / fileName).string();
    }

    void appendPoints(std::vector<uint8_t>& blob,
        const std::vector<Ut::Vec2d>& points,
        uint32_t& offset,
        uint32_t& size)
    {
        offset = static_cast<uint32_t>(blob.size());
        for (const auto& p : points)
        {
            const double xy[2] = { p.x(), p.y() };
            const auto* bytes = reinterpret_cast<const uint8_t*>(xy);
            blob.insert(blob.end(), bytes, bytes + sizeof(xy));
        }
        size = static_cast<uint32_t>(blob.size()) - offset;
    }
}  // namespace

// R1 回归：混合场景（开放折线 + 圆 + 闭合多段线）导出再导入后填充，
// 开放折线必须被跳过，不得产生任何越界环；圆与闭合多段线的输出与基线逐项一致。
TEST(DxfEngineRoundTripTest, OpenPathStaysOpenAfterRoundTripAndProducesNoOutOfBoundRings)
{
    std::vector<uint8_t> blob;
    std::vector<Fio::EntityInfo> entities(3);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Polyline;
    entities[0].layerSourceId = 1;
    entities[0].vertexCount = 3;
    // 开放折线放在 y=50 以上，作为“越界”的判定区
    DxfEngineRoundTrip::appendPoints(blob,
        { Ut::Vec2d(0.0, 50.0), Ut::Vec2d(10.0, 50.0), Ut::Vec2d(10.0, 60.0) },
        entities[0].extensionDataOffset,
        entities[0].extensionDataSize);

    entities[1].sourceId = 2;
    entities[1].type = Fio::EntityType::Circle;
    entities[1].layerSourceId = 1;
    entities[1].circle = { 0.0, 0.0, 5.0 };

    entities[2].sourceId = 3;
    entities[2].type = Fio::EntityType::Polygon;
    entities[2].layerSourceId = 1;
    entities[2].vertexCount = 4;
    DxfEngineRoundTrip::appendPoints(blob,
        { Ut::Vec2d(20.0, 0.0), Ut::Vec2d(30.0, 0.0), Ut::Vec2d(30.0, 10.0), Ut::Vec2d(20.0, 10.0) },
        entities[2].extensionDataOffset,
        entities[2].extensionDataSize);

    const std::vector<Fio::IrLayerInfo> layers = { DxfTest::makeLayer(1, "0") };
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    const std::string path = DxfEngineRoundTrip::tempPath("apr_dxf_mixed_open_closed.dxf");
    Fio::DxfFileWriter writer;
    char err[1024] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    Fio::DxfParser parser;
    const Fio::FioParseResult ir = parser.parseToIR(path.c_str());
    ASSERT_EQ(ir.entityCount, 3u);

    // IR → Engine 图元，走真实导入链路
    std::vector<std::unique_ptr<Eg::AprEntity>> imported;
    std::vector<Eg::AprEntity*> mixed;
    for (uint32_t i = 0; i < ir.entityCount; ++i)
    {
        std::unique_ptr<Eg::AprEntity> entity = Eg::convertFio2DEntity(ir.entities[i], ir.extensionBlob);
        ASSERT_TRUE(entity != nullptr) << "convert failed at entity " << i;
        mixed.push_back(entity.get());
        imported.push_back(std::move(entity));
    }

    Eg::ContourFillParameters params;
    params.dOffsetDistance = 1.0;
    params.bAutoMaxLayers = false;
    params.nMaxLayers = 2;
    params.dMinArea = 0.0;

    std::vector<Eg::Geo2DRingLayer> mixedLayers;
    double mixedLength = 0.0;
    int skippedOpen = 0;
    ASSERT_TRUE(Eg::EntityContourFiller::computeRings(mixed, params, mixedLayers, mixedLength, &skippedOpen));
    EXPECT_GE(skippedOpen, 1) << "开放折线没有被判定为开路径";

    int outOfBoundRings = 0;
    for (const auto& layerRings : mixedLayers)
    {
        for (const auto& ring : layerRings.rings)
        {
            for (const auto& point : ring)
            {
                if (point.y() > 40.0)
                {
                    ++outOfBoundRings;
                    break;
                }
            }
        }
    }
    EXPECT_EQ(outOfBoundRings, 0) << "开放折线被闭合后产生了越界填充环";

    // 基线：只用圆与闭合多段线填充，结果必须与混合场景完全一致
    std::vector<Eg::AprEntity*> baseline{ mixed[1], mixed[2] };
    std::vector<Eg::Geo2DRingLayer> baselineLayers;
    double baselineLength = 0.0;
    int baselineSkipped = 0;
    ASSERT_TRUE(Eg::EntityContourFiller::computeRings(
        baseline, params, baselineLayers, baselineLength, &baselineSkipped));
    EXPECT_EQ(baselineSkipped, 0);

    size_t mixedRings = 0;
    for (const auto& l : mixedLayers)
    {
        mixedRings += l.rings.size();
    }
    size_t baselineRings = 0;
    for (const auto& l : baselineLayers)
    {
        baselineRings += l.rings.size();
    }
    EXPECT_EQ(mixedRings, baselineRings);
    EXPECT_EQ(mixedLayers.size(), baselineLayers.size());
    EXPECT_NEAR(mixedLength, baselineLength, 1e-9) << "圆/闭合多段线的填充结果被改变";

    DxfTest::removeFile(path);
}
