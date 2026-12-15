// UG/IGES 写出后再经文件解析工厂读回的几何往返测试。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/FileParserFactory.h"
#include "FileIO/IFileParser.h"
#include "FileIO/Writers/UgWriter.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
    constexpr double kAngleTolerance = 1e-6;
    constexpr double kCoordinateTolerance = 1e-6;

    void appendUgDoubles(std::vector<uint8_t>& blob, const std::vector<double>& values, uint32_t& offset,
        uint32_t& size)
    {
        offset = static_cast<uint32_t>(blob.size());
        for (const double value : values)
        {
            const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
            blob.insert(blob.end(), bytes, bytes + sizeof(value));
        }
        size = static_cast<uint32_t>(blob.size()) - offset;
    }

    void expectAngleNear(double actual, double expected)
    {
        const double difference = std::remainder(actual - expected, 2.0 * 3.14159265358979323846);
        EXPECT_NEAR(difference, 0.0, kAngleTolerance);
    }
}  // namespace

class UgRoundTripTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        const auto* testInfo = ::testing::UnitTest::GetInstance()->current_test_info();
        path_ = (std::filesystem::temp_directory_path() /
                    (std::string("ug_roundtrip_") + testInfo->name() + ".igs"))
                    .string();
    }

    void TearDown() override
    {
        if (::testing::Test::HasFailure())
        {
            std::fprintf(stderr, "UG_DEBUG_FILE=%s\n", path_.c_str());
        }
        else
        {
            DxfTest::removeFile(path_);
        }
    }

    bool write(const std::vector<Fio::EntityInfo>& entities, std::vector<uint8_t>& blob)
    {
        const std::vector<Fio::IrLayerInfo> layers;
        const Fio::FioExportDocument document = DxfTest::makeExportDoc(entities, layers, blob);
        Fio::UgWriter writer;
        char error[512] = {};
        const bool ok = writer.writeDocument(path_.c_str(), document, error, sizeof(error));
        EXPECT_TRUE(ok) << error;
        return ok;
    }

    Fio::FioParseResult parse()
    {
        auto& factory = Fio::FileParserFactory::instance();
        Fio::IFileParser* parser = factory.createParser(Fio::FileFormat::UG);
        if (parser == nullptr)
        {
            ADD_FAILURE() << "File parser factory did not create a UG parser";
            return {};
        }

        // 返回的 POD 与扩展数据均由解析器内部缓冲区持有；调用方必须立即消费。
        const Fio::FioParseResult result = parser->parseToIR(path_.c_str());
        factory.destroyParser(parser);
        return result;
    }

    std::string path_;
};

TEST_F(UgRoundTripTest, LineEndpoints)
{
    std::vector<Fio::EntityInfo> entities(1);
    entities[0] = DxfTest::makeLineEntity(1, 0, 1.25, -2.5, 8.75, 4.5);
    std::vector<uint8_t> blob;
    ASSERT_TRUE(write(entities, blob));

    const Fio::FioParseResult result = parse();
    ASSERT_EQ(result.entityCount, 1u);
    ASSERT_EQ(result.entities[0].type, Fio::EntityType::Line);
    const Fio::EntityInfo& entity = result.entities[0];
    EXPECT_NEAR(entity.line.x1, 1.25, kCoordinateTolerance);
    EXPECT_NEAR(entity.line.y1, -2.5, kCoordinateTolerance);
    EXPECT_NEAR(entity.line.x2, 8.75, kCoordinateTolerance);
    EXPECT_NEAR(entity.line.y2, 4.5, kCoordinateTolerance);
}

TEST_F(UgRoundTripTest, CircleCenterAndRadius)
{
    std::vector<Fio::EntityInfo> entities(1);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Circle;
    entities[0].circle = { -3.5, 4.25, 6.5 };
    std::vector<uint8_t> blob;
    ASSERT_TRUE(write(entities, blob));

    const Fio::FioParseResult result = parse();
    ASSERT_EQ(result.entityCount, 1u);
    ASSERT_EQ(result.entities[0].type, Fio::EntityType::Circle);
    const Fio::EntityInfo& entity = result.entities[0];
    EXPECT_NEAR(entity.circle.cx, -3.5, kCoordinateTolerance);
    EXPECT_NEAR(entity.circle.cy, 4.25, kCoordinateTolerance);
    EXPECT_NEAR(entity.circle.r, 6.5, kCoordinateTolerance);
}

TEST_F(UgRoundTripTest, ArcCenterRadiusAndAngles)
{
    constexpr double kStartAngle = 0.35;
    constexpr double kEndAngle = 2.1;

    std::vector<Fio::EntityInfo> entities(1);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Arc;
    entities[0].arc = { 2.0, 3.0, 4.0, kStartAngle, kEndAngle };
    std::vector<uint8_t> blob;
    ASSERT_TRUE(write(entities, blob));

    const Fio::FioParseResult result = parse();
    ASSERT_EQ(result.entityCount, 1u);
    ASSERT_EQ(result.entities[0].type, Fio::EntityType::Arc);
    const Fio::EntityInfo& entity = result.entities[0];
    EXPECT_NEAR(entity.arc.cx, 2.0, kCoordinateTolerance);
    EXPECT_NEAR(entity.arc.cy, 3.0, kCoordinateTolerance);
    EXPECT_NEAR(entity.arc.r, 4.0, kCoordinateTolerance);
    expectAngleNear(entity.arc.sa, kStartAngle);
    expectAngleNear(entity.arc.ea, kEndAngle);
}

TEST_F(UgRoundTripTest, PolylineVerticesAcrossParameterRecords)
{
    std::vector<double> expected;
    for (int i = 0; i < 20; ++i)
    {
        expected.push_back(-20.0 + 1.5 * i);
        expected.push_back(4.0 + 2.25 * (i % 3));
    }

    std::vector<uint8_t> blob;
    std::vector<Fio::EntityInfo> entities(1);
    entities[0].sourceId = 1;
    entities[0].type = Fio::EntityType::Polyline;
    entities[0].vertexCount = static_cast<uint32_t>(expected.size() / 2);
    appendUgDoubles(
        blob, expected, entities[0].extensionDataOffset, entities[0].extensionDataSize);
    ASSERT_TRUE(write(entities, blob));

    const Fio::FioParseResult result = parse();
    ASSERT_EQ(result.entityCount, 1u);
    ASSERT_EQ(result.entities[0].type, Fio::EntityType::Polyline);
    const Fio::EntityInfo& entity = result.entities[0];
    ASSERT_EQ(entity.vertexCount, expected.size() / 2);
    ASSERT_NE(result.extensionBlob.data, nullptr);
    ASSERT_LE(static_cast<size_t>(entity.extensionDataOffset) + entity.extensionDataSize,
        result.extensionBlob.size);
    ASSERT_EQ(entity.extensionDataSize, expected.size() * sizeof(double));

    std::vector<double> actual(expected.size());
    std::memcpy(actual.data(), result.extensionBlob.data + entity.extensionDataOffset,
        entity.extensionDataSize);
    for (size_t i = 0; i < expected.size(); ++i)
    {
        EXPECT_NEAR(actual[i], expected[i], kCoordinateTolerance) << "vertex component index=" << i;
    }
}
