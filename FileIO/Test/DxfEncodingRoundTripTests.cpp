// DXF 编码与图层往返回归测试
//
// 覆盖三条曾经失败的链路：
//   1. 中文图层名导出后无法被自己读回（R12 + UTF-8 原始字节，导入器按组码/值行结构解析失败）；
//   2. 中文图元文本没有导出通道，往返后文本丢失；
//   3. 隐藏图层的可见性在导出时丢失（LAYER 表 70 组码恒写 0）。
// 另加一条老文件回归：纯 ASCII 的 R12 文件（含 CRLF）导入行为不得退化。
//
// 这些用例都要求「真的读回来断言」，只断言导出成功不算通过。
// 输入改为中立 IR（FioExportDocument）：writer 不再接触 Engine 图元。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/FileIOManager.h"
#include "FileIO/Parsers/DxfParser.h"
#include "FileIO/Writers/DxfFileWriter.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace DxfRoundTrip
{
    std::string tempPath(const char* fileName)
    {
        return (std::filesystem::temp_directory_path() / fileName).string();
    }

    std::string readAll(const std::string& path)
    {
        std::ifstream in(path, std::ios::binary);
        if (!in.good())
        {
            return {};
        }
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    // 按图层名在 IR 里查 sourceId；找不到返回 0
    uint32_t findLayerId(const Fio::FioParseResult& r, const std::string& name)
    {
        for (uint32_t i = 0; i < r.layerCount; ++i)
        {
            if (name == r.layers[i].name)
            {
                return r.layers[i].sourceId;
            }
        }
        return 0;
    }

    const Fio::IrLayerInfo* findLayer(const Fio::FioParseResult& r, const std::string& name)
    {
        for (uint32_t i = 0; i < r.layerCount; ++i)
        {
            if (name == r.layers[i].name)
            {
                return &r.layers[i];
            }
        }
        return nullptr;
    }
}  // namespace

// 中文图层名：导出必须声明 ANSI_936 且写出 GBK 字节；同版本导入后图层名逐字一致，
// 图元的图层归属也必须落在各自图层上（不能全塌到默认层）。
TEST(DxfEncodingRoundTripTest, ChineseLayerNamesRoundTripExactly)
{
    const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 1, 0.0, 0.0, 10.0, 0.0),
        DxfTest::makeLineEntity(2, 2, 0.0, 5.0, 10.0, 5.0) };
    const std::vector<Fio::IrLayerInfo> layers = { DxfTest::makeLayer(1, "切割层", 0xFFFF0000),
        DxfTest::makeLayer(2, "雕刻层", 0xFF00FF00) };
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    const std::string path = DxfRoundTrip::tempPath("apr_dxf_chinese_layers.dxf");
    Fio::DxfFileWriter writer;
    char err[1024] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    const std::string raw = DxfRoundTrip::readAll(path);
    ASSERT_FALSE(raw.empty());
    // 非 ASCII 必须走代码页声明 + GBK 字节，不能把 UTF-8 字节直接塞进 R12
    EXPECT_NE(raw.find("$DWGCODEPAGE"), std::string::npos);
    EXPECT_NE(raw.find("ANSI_936"), std::string::npos);
    EXPECT_NE(raw.find("\xC7\xD0\xB8\xEE\xB2\xE3"), std::string::npos);              // 切割层 (GBK)
    EXPECT_EQ(raw.find("\xE5\x88\x87\xE5\x89\xB2\xE5\xB1\x82"), std::string::npos);  // 切割层 (UTF-8)

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 2u);
    ASSERT_EQ(r.layerCount, 2u);

    const uint32_t cutId = DxfRoundTrip::findLayerId(r, "切割层");
    const uint32_t engraveId = DxfRoundTrip::findLayerId(r, "雕刻层");
    ASSERT_NE(cutId, 0u) << "中文图层名未被逐字读回";
    ASSERT_NE(engraveId, 0u) << "中文图层名未被逐字读回";
    EXPECT_NE(cutId, engraveId);

    EXPECT_EQ(r.entities[0].layerSourceId, cutId);
    EXPECT_EQ(r.entities[1].layerSourceId, engraveId);

    DxfTest::removeFile(path);
}

// 中文图元文本：导出后必须能被读回，内容逐字一致，位置/高度/旋转不丢。
TEST(DxfEncodingRoundTripTest, ChineseTextContentRoundTrips)
{
    Fio::EntityInfo text{};
    text.sourceId = 1;
    text.type = Fio::EntityType::Text;
    text.layerSourceId = 7;
    text.text.x = 5.0;
    text.text.y = 6.0;
    text.text.h = 2.5;
    text.text.a = 0.3;
    std::strncpy(text.text.text, "内孔加工", sizeof(text.text.text) - 1);

    const std::vector<Fio::EntityInfo> entities = { text };
    const std::vector<Fio::IrLayerInfo> layers = { DxfTest::makeLayer(7, "文字层") };
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    const std::string path = DxfRoundTrip::tempPath("apr_dxf_chinese_text.dxf");
    Fio::DxfFileWriter writer;
    char err[1024] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    const std::string raw = DxfRoundTrip::readAll(path);
    ASSERT_FALSE(raw.empty());
    EXPECT_NE(raw.find("\xC4\xDA\xBF\xD7\xBC\xD3\xB9\xA4"), std::string::npos);  // 内孔加工 (GBK)
    EXPECT_EQ(raw.find("\xE5\x86\x85\xE5\xAD\x94"), std::string::npos);          // 内孔 (UTF-8)

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    ASSERT_EQ(r.entities[0].type, Fio::EntityType::Text);
    EXPECT_STREQ(r.entities[0].text.text, "内孔加工");
    EXPECT_NEAR(r.entities[0].text.x, 5.0, 1e-9);
    EXPECT_NEAR(r.entities[0].text.y, 6.0, 1e-9);
    EXPECT_NEAR(r.entities[0].text.h, 2.5, 1e-9);
    EXPECT_NEAR(r.entities[0].text.a, 0.3, 1e-6);

    DxfTest::removeFile(path);
}

// 隐藏图层：LAYER 表 70 组码必须带 bit0，导入侧能读回 visible=false。
TEST(DxfEncodingRoundTripTest, HiddenLayerVisibilityRoundTrips)
{
    const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 1, 0.0, 0.0, 1.0, 0.0),
        DxfTest::makeLineEntity(2, 2, 0.0, 1.0, 1.0, 1.0) };
    const std::vector<Fio::IrLayerInfo> layers = { DxfTest::makeLayer(1, "VISIBLE", 0xFF000000, true),
        DxfTest::makeLayer(2, "HIDDEN", 0xFF000000, false) };
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    const std::string path = DxfRoundTrip::tempPath("apr_dxf_hidden_layer.dxf");
    Fio::DxfFileWriter writer;
    char err[1024] = {};
    ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 2u);

    const Fio::IrLayerInfo* visibleInfo = DxfRoundTrip::findLayer(r, "VISIBLE");
    const Fio::IrLayerInfo* hiddenInfo = DxfRoundTrip::findLayer(r, "HIDDEN");
    ASSERT_NE(visibleInfo, nullptr);
    ASSERT_NE(hiddenInfo, nullptr);
    EXPECT_TRUE(visibleInfo->visible);
    EXPECT_FALSE(hiddenInfo->visible) << "隐藏图层往返后可见性丢失（LAYER 70 未带 bit0）";

    DxfTest::removeFile(path);
}

// 老文件回归：纯 ASCII 的 R12 DXF（CRLF 行尾、无 $DWGCODEPAGE、多层）导入行为不变。
TEST(DxfEncodingRoundTripTest, LegacyAsciiR12FileStillImports)
{
    // 手工构造 R12 形状的最小文件，刻意使用 CRLF：这是 Windows 下 AutoCAD R12 的常见输出
    std::string s;
    s += "0\r\nSECTION\r\n2\r\nHEADER\r\n";
    s += "9\r\n$ACADVER\r\n1\r\nAC1009\r\n";
    s += "0\r\nENDSEC\r\n";
    s += "0\r\nSECTION\r\n2\r\nTABLES\r\n";
    s += "0\r\nTABLE\r\n2\r\nLAYER\r\n70\r\n2\r\n";
    s += "0\r\nLAYER\r\n2\r\nCUT\r\n70\r\n0\r\n62\r\n1\r\n6\r\nCONTINUOUS\r\n";
    s += "0\r\nLAYER\r\n2\r\nENGRAVE\r\n70\r\n0\r\n62\r\n2\r\n6\r\nCONTINUOUS\r\n";
    s += "0\r\nENDTAB\r\n0\r\nENDSEC\r\n";
    s += "0\r\nSECTION\r\n2\r\nBLOCKS\r\n0\r\nENDSEC\r\n";
    s += "0\r\nSECTION\r\n2\r\nENTITIES\r\n";
    s += "0\r\nLINE\r\n8\r\nCUT\r\n10\r\n0.0\r\n20\r\n0.0\r\n30\r\n0.0\r\n11\r\n10.0\r\n21\r\n0.0\r\n31\r\n0.0\r\n";
    s += "0\r\nTEXT\r\n8\r\nENGRAVE\r\n10\r\n1.0\r\n20\r\n2.0\r\n30\r\n0.0\r\n40\r\n3.0\r\n1\r\nLEGACY ASCII\r\n";
    s += "0\r\nENDSEC\r\n0\r\nEOF\r\n";

    const std::string path = DxfRoundTrip::tempPath("apr_dxf_legacy_r12_ascii.dxf");
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.good());
        out.write(s.data(), static_cast<std::streamsize>(s.size()));
    }

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 2u) << "老 ASCII R12 文件解析失败";
    ASSERT_EQ(r.layerCount, 2u);

    const uint32_t cutId = DxfRoundTrip::findLayerId(r, "CUT");
    const uint32_t engraveId = DxfRoundTrip::findLayerId(r, "ENGRAVE");
    ASSERT_NE(cutId, 0u);
    ASSERT_NE(engraveId, 0u);

    EXPECT_EQ(r.entities[0].type, Fio::EntityType::Line);
    EXPECT_EQ(r.entities[0].layerSourceId, cutId);
    EXPECT_EQ(r.entities[1].type, Fio::EntityType::Text);
    EXPECT_EQ(r.entities[1].layerSourceId, engraveId);
    EXPECT_STREQ(r.entities[1].text.text, "LEGACY ASCII");

    DxfTest::removeFile(path);
}

// 读取失败时，错误信息必须能指向「版本/编码」，而不是笼统的读取失败。
TEST(DxfEncodingRoundTripTest, ReadFailureErrorPointsToDeclaredVersion)
{
    std::string entitiesBody;
    entitiesBody += "0\nLINE\n8\n0\n10\n0.0\n20\n0.0\n30\n0.0\n11\n1.0\n21\n0.0\n31\n0.0\n";

    const std::string header = "9\n$ACADVER\n1\nAC1021\n";
    const std::string path = DxfTest::writeDxf("apr_dxf_version_mismatch.dxf", header, std::string(), entitiesBody);
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    EXPECT_EQ(r.entityCount, 0u);

    // 失败信息要带结构化原因，并透出文件自己声明的版本/代码页
    const std::string err = parser.lastError() ? parser.lastError() : "";
    EXPECT_NE(err.find("cause="), std::string::npos) << err;
    EXPECT_NE(err.find("ACADVER=AC1021"), std::string::npos) << err;

    // 经 FileIOManager 导入时，同一原因必须写进 errorBuffer（用户看到的就是这句）
    Fio::FileIOManager mgr;
    Fio::FioParseResult ir;
    char buf[1024] = {};
    EXPECT_FALSE(mgr.importToIR(path.c_str(), Fio::FileFormat::DXF, &ir, buf, sizeof(buf)));
    EXPECT_NE(std::string(buf).find("ACADVER=AC1021"), std::string::npos) << buf;

    DxfTest::removeFile(path);
}

// R3：图层名按字节数校验；255 字节通过，畸形 IR（无 NUL 的 256 字节）在写文件前被拒绝。
TEST(DxfEncodingRoundTripTest, LayerNameByteLimitIsEnforcedBeforeWriting)
{
    Fio::DxfFileWriter writer;
    Fio::DxfParser parser;

    // 1) ASCII 恰好 255 字节：通过并逐字读回
    const std::string asciiAtLimit(255, 'a');
    {
        const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 1, 0.0, 0.0, 1.0, 0.0) };
        const std::vector<Fio::IrLayerInfo> layers = { DxfTest::makeLayer(1, asciiAtLimit) };
        std::vector<uint8_t> blob;
        const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

        const std::string path = DxfRoundTrip::tempPath("apr_dxf_layer_name_ascii_limit.dxf");
        char err[1024] = {};
        ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

        const Fio::FioParseResult ir = parser.parseToIR(path.c_str());
        ASSERT_EQ(ir.layerCount, 1u);
        EXPECT_EQ(asciiAtLimit, ir.layers[0].name);
        DxfTest::removeFile(path);
    }

    // 2) 中文 85 字 = 170 字节 GBK / 255 字节 UTF-8：通过并逐字读回
    std::string chineseAtLimit;
    for (int i = 0; i < 85; ++i)
    {
        chineseAtLimit += "切";
    }
    {
        const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 1, 0.0, 0.0, 1.0, 0.0) };
        const std::vector<Fio::IrLayerInfo> layers = { DxfTest::makeLayer(1, chineseAtLimit) };
        std::vector<uint8_t> blob;
        const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

        const std::string path = DxfRoundTrip::tempPath("apr_dxf_layer_name_cn_limit.dxf");
        char err[1024] = {};
        ASSERT_TRUE(writer.writeDocument(path.c_str(), doc, err, sizeof(err))) << err;

        const Fio::FioParseResult ir = parser.parseToIR(path.c_str());
        ASSERT_EQ(ir.layerCount, 1u);
        EXPECT_EQ(chineseAtLimit, ir.layers[0].name);
        DxfTest::removeFile(path);
    }

    // 3) 无 NUL 的 256 字节 ASCII：必须有界读取并拒绝，不能读越界
    {
        std::vector<Fio::IrLayerInfo> layers(1);
        layers[0].sourceId = 1;
        std::memset(layers[0].name, 'b', sizeof(layers[0].name));
        const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 1, 0.0, 0.0, 1.0, 0.0) };
        std::vector<uint8_t> blob;
        const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

        const std::string path = DxfRoundTrip::tempPath("apr_dxf_layer_name_ascii_over.dxf");
        std::filesystem::remove(path);
        char err[1024] = {};
        EXPECT_FALSE(writer.writeDocument(path.c_str(), doc, err, sizeof(err)));
        const std::string message(err);
        EXPECT_NE(message.find("256"), std::string::npos) << message;
        EXPECT_NE(message.find("255"), std::string::npos) << message;
        EXPECT_NE(message.find("Rename"), std::string::npos) << message;
        EXPECT_FALSE(std::filesystem::exists(path)) << "拒绝发生在写文件之后，留下了半截文件";
    }

    // 4) 无 NUL 的中文 256 字节：UTF-8 侧超限，必须拒绝
    {
        std::vector<Fio::IrLayerInfo> layers(1);
        layers[0].sourceId = 1;
        const std::string chineseOver = chineseAtLimit + "x";
        std::memset(layers[0].name, 0, sizeof(layers[0].name));
        std::memcpy(layers[0].name, chineseOver.data(), std::min(chineseOver.size(), sizeof(layers[0].name)));

        const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 1, 0.0, 0.0, 1.0, 0.0) };
        std::vector<uint8_t> blob;
        const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

        const std::string path = DxfRoundTrip::tempPath("apr_dxf_layer_name_cn_over.dxf");
        std::filesystem::remove(path);
        char err[1024] = {};
        EXPECT_FALSE(writer.writeDocument(path.c_str(), doc, err, sizeof(err)));
        const std::string message(err);
        EXPECT_NE(message.find("256"), std::string::npos) << message;
        EXPECT_NE(message.find("255"), std::string::npos) << message;
        EXPECT_FALSE(std::filesystem::exists(path));
    }
}

// 空文档：与旧 writer 一致，明确失败而不是写一个空文件。
TEST(DxfEncodingRoundTripTest, EmptyDocumentIsRejected)
{
    Fio::DxfFileWriter writer;
    Fio::FioExportDocument doc{};
    char err[512] = {};
    EXPECT_FALSE(writer.writeDocument("empty.dxf", doc, err, sizeof(err)));
    EXPECT_NE(std::string(err).find("No entities"), std::string::npos) << err;
}

// 图元引用了不存在的图层 id：必须在打开文件前拒绝（IR 是跨边界数据，不能默认可信）。
TEST(DxfEncodingRoundTripTest, MissingLayerReferenceIsRejected)
{
    const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 99, 0.0, 0.0, 1.0, 0.0) };
    const std::vector<Fio::IrLayerInfo> layers = { DxfTest::makeLayer(1, "ONLY") };
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument doc = DxfTest::makeExportDoc(entities, layers, blob);

    Fio::DxfFileWriter writer;
    const std::string path = DxfRoundTrip::tempPath("apr_dxf_missing_layer.dxf");
    std::filesystem::remove(path);
    char err[512] = {};
    EXPECT_FALSE(writer.writeDocument(path.c_str(), doc, err, sizeof(err)));
    EXPECT_NE(std::string(err).find("missing layer"), std::string::npos) << err;
    EXPECT_FALSE(std::filesystem::exists(path));
}
