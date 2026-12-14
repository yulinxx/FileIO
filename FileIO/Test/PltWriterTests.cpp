// PltWriter：IR → HPGL 的基本映射（不依赖 Engine）。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/Writers/PltWriter.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    std::string pltTempPath(const char* fileName)
    {
        return (std::filesystem::temp_directory_path() / fileName).string();
    }

    std::string pltReadAll(const std::string& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in.good())
        {
            return {};
        }
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
}  // namespace

TEST(PltWriterTest, LineBecomesPenDownMove)
{
    const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 0, 0.0, 0.0, 10.0, 5.0) };
    const std::vector<Fio::IrLayerInfo> layers;
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    Fio::PltWriter writer;
    char err[512] = {};
    const std::string path = pltTempPath("plt_writer_ir.plt");
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    const std::string text = pltReadAll(path);
    EXPECT_NE(text.find("PU"), std::string::npos);
    EXPECT_NE(text.find("PD"), std::string::npos);

    DxfTest::removeFile(path);
}

TEST(PltWriterTest, CircleBecomesCircleCommand)
{
    Fio::EntityInfo circle{};
    circle.sourceId = 1;
    circle.type = Fio::EntityType::Circle;
    circle.circle = { 0.0, 0.0, 5.0 };

    const std::vector<Fio::EntityInfo> entities = { circle };
    const std::vector<Fio::IrLayerInfo> layers;
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    Fio::PltWriter writer;
    char err[512] = {};
    const std::string path = pltTempPath("plt_writer_circle.plt");
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    const std::string text = pltReadAll(path);
    EXPECT_NE(text.find("CI"), std::string::npos);

    DxfTest::removeFile(path);
}

TEST(PltWriterTest, EmptyDocumentIsRejected)
{
    Fio::PltWriter writer;
    Fio::FioExportDocument doc{};
    char err[512] = {};
    EXPECT_FALSE(writer.writeDocument("empty.plt", doc, err, sizeof(err)));
    EXPECT_NE(std::string(err).find("No entities"), std::string::npos) << err;
}
