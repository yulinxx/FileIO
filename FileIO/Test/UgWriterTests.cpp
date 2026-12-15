// UgWriter：IR → IGES 5.3 的基本映射（不依赖 Engine）。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/Writers/UgWriter.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    std::string ugTempPath(const char* fileName)
    {
        return (std::filesystem::temp_directory_path() / fileName).string();
    }

    std::string ugReadAll(const std::string& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in.good())
        {
            return {};
        }
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
}  // namespace

TEST(UgWriterTest, LineAndCircleProduceIgesSections)
{
    std::vector<Fio::EntityInfo> entities(2);
    entities[0] = DxfTest::makeLineEntity(1, 0, 0.0, 0.0, 10.0, 0.0);
    entities[1].sourceId = 2;
    entities[1].type = Fio::EntityType::Circle;
    entities[1].circle = { 0.0, 0.0, 3.0 };

    const std::vector<Fio::IrLayerInfo> layers;
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    Fio::UgWriter writer;
    char err[512] = {};
    const std::string path = ugTempPath("ug_writer_ir.igs");
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    const std::string text = ugReadAll(path);
    ASSERT_FALSE(text.empty());
    EXPECT_EQ(text.back(), '\n');
    EXPECT_NE(text.find("     110"), std::string::npos) << "Line was not written as IGES 110";
    EXPECT_NE(text.find("     100"), std::string::npos) << "Circle was not written as IGES 100";
    EXPECT_EQ(text.find("     116"), std::string::npos) << "Line must not be written as IGES 116 point";
    EXPECT_EQ(text.find("     102"), std::string::npos) << "Circle must not rely on unsupported IGES 102";

    DxfTest::removeFile(path);
}

TEST(UgWriterTest, EmptyDocumentIsRejected)
{
    Fio::UgWriter writer;
    Fio::FioExportDocument doc{};
    char err[512] = {};
    EXPECT_FALSE(writer.writeDocument("empty.igs", doc, err, sizeof(err)));
    EXPECT_NE(std::string(err).find("No entities"), std::string::npos) << err;
}
