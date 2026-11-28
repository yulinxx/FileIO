// DXF 块引用（BLOCK/INSERT）导入测试
//
// 这批测试守的是三条容易回归的规则：
//   1. 块定义里的图元不得直接出现在模型空间（早先 addBlock/endBlock 是空实现，会漏出来）；
//   2. INSERT 必须实例化出图元，并按 平移/旋转/缩放/阵列 正确变换；
//   3. 每个实例落在一个群组里，嵌套块形成群组父子链。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/Parsers/DxfParser.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

using DxfTest::blockWithLine;
using DxfTest::insertOf;
using DxfTest::removeFile;
using DxfTest::writeDxf;

TEST(DxfBlockTest, BlockDefinitionEntitiesDoNotLeakIntoModelSpace)
{
    // 只有块定义、没有任何 INSERT：模型空间应当一个图元都没有
    const std::string path = writeDxf("apr_dxf_block_unused.dxf", blockWithLine("UNUSED"), "");
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    EXPECT_EQ(r.entityCount, 0u);
    EXPECT_EQ(r.groupCount, 0u);
    removeFile(path);
}

TEST(DxfBlockTest, InsertInstantiatesTranslatedEntitiesInsideGroup)
{
    const std::string path = writeDxf("apr_dxf_block_insert.dxf", blockWithLine("BLK"), insertOf("BLK", 100.0, 50.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    ASSERT_EQ(r.groupCount, 1u);

    const Fio::EntityInfo& e = r.entities[0];
    EXPECT_EQ(e.type, Fio::EntityType::Line);
    EXPECT_NEAR(e.line.x1, 100.0, 1e-9);
    EXPECT_NEAR(e.line.y1, 50.0, 1e-9);
    EXPECT_NEAR(e.line.x2, 110.0, 1e-9);
    EXPECT_NEAR(e.line.y2, 50.0, 1e-9);

    // 实例化出的图元必须归到该次引用的群组下
    EXPECT_EQ(e.groupSourceId, r.groups[0].sourceId);
    EXPECT_EQ(r.groups[0].parentSourceId, 0u);
    removeFile(path);
}

TEST(DxfBlockTest, InsertAppliesBasePointScaleAndRotation)
{
    // 基点 (10,0)：块内直线 (0,0)-(10,0) 先平移成 (-10,0)-(0,0)
    // 再 2 倍缩放 → (-20,0)-(0,0)，再旋转 90° → (0,-20)-(0,0)，最后平移到 (5,5)
    const std::string path = writeDxf(
        "apr_dxf_block_xform.dxf", blockWithLine("BLK", 10.0, 0.0), insertOf("BLK", 5.0, 5.0, 2.0, 2.0, 90.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);

    const Fio::EntityInfo& e = r.entities[0];
    EXPECT_NEAR(e.line.x1, 5.0, 1e-6);
    EXPECT_NEAR(e.line.y1, -15.0, 1e-6);
    EXPECT_NEAR(e.line.x2, 5.0, 1e-6);
    EXPECT_NEAR(e.line.y2, 5.0, 1e-6);
    removeFile(path);
}

TEST(DxfBlockTest, InsertArrayProducesSingleGroup)
{
    // 2 列 x 3 行，列距 20、行距 30
    const std::string path = writeDxf(
        "apr_dxf_block_array.dxf", blockWithLine("BLK"), insertOf("BLK", 0.0, 0.0, 1.0, 1.0, 0.0, 2, 3, 20.0, 30.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    EXPECT_EQ(r.entityCount, 6u);
    // 一次 INSERT 引用（整个阵列）= 一个群组，而不是每格一个同名群组
    EXPECT_EQ(r.groupCount, 1u);

    // 所有单元格图元都归到同一个群组
    for (uint32_t i = 0; i < r.entityCount; ++i)
    {
        EXPECT_EQ(r.entities[i].groupSourceId, r.groups[0].sourceId);
    }

    // 每个单元格的起点应落在 (col*20, row*30)
    std::vector<std::pair<double, double>> starts;
    for (uint32_t i = 0; i < r.entityCount; ++i)
    {
        starts.emplace_back(r.entities[i].line.x1, r.entities[i].line.y1);
    }
    const bool hasCorner = std::any_of(starts.begin(), starts.end(), [](const auto& p) {
        return std::fabs(p.first - 20.0) < 1e-6 && std::fabs(p.second - 60.0) < 1e-6;
    });
    EXPECT_TRUE(hasCorner);
    removeFile(path);
}

TEST(DxfBlockTest, NestedBlockFormsGroupHierarchy)
{
    // OUTER 内部引用 INNER：展开后应出现父子两级群组
    std::string blocks = blockWithLine("INNER");
    blocks += "0\nBLOCK\n2\nOUTER\n70\n0\n10\n0.0\n20\n0.0\n30\n0.0\n3\nOUTER\n1\n\n";
    blocks += insertOf("INNER", 5.0, 0.0);
    blocks += "0\nENDBLK\n";

    const std::string path = writeDxf("apr_dxf_block_nested.dxf", blocks, insertOf("OUTER", 1000.0, 0.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    ASSERT_EQ(r.groupCount, 2u);

    // 顶层群组（OUTER）无父，子群组（INNER）指向它
    EXPECT_EQ(r.groups[0].parentSourceId, 0u);
    EXPECT_EQ(r.groups[1].parentSourceId, r.groups[0].sourceId);

    // 坐标：INNER 内直线起点 (0,0) → OUTER 内偏移 (5,0) → 模型空间 (1005,0)
    EXPECT_NEAR(r.entities[0].line.x1, 1005.0, 1e-6);
    EXPECT_NEAR(r.entities[0].line.y1, 0.0, 1e-6);
    EXPECT_EQ(r.entities[0].groupSourceId, r.groups[1].sourceId);
    removeFile(path);
}

TEST(DxfBlockTest, InsertOfUndefinedBlockWarnsAndProducesNothing)
{
    const std::string path = writeDxf("apr_dxf_block_missing.dxf", "", insertOf("NOPE", 0.0, 0.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    EXPECT_EQ(r.entityCount, 0u);
    EXPECT_GE(r.warningCount, 1u);
    removeFile(path);
}

TEST(DxfBlockTest, ModelSpaceEntitiesStillImportAlongsideBlocks)
{
    // 块定义与模型空间图元混排时，两者都不能互相吞掉
    std::string entities = insertOf("BLK", 0.0, 0.0);
    entities += "0\nCIRCLE\n8\n0\n10\n7.0\n20\n8.0\n30\n0.0\n40\n3.0\n";

    const std::string path = writeDxf("apr_dxf_block_mixed.dxf", blockWithLine("BLK"), entities);
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 2u);

    bool hasCircle = false;
    bool hasLine = false;
    for (uint32_t i = 0; i < r.entityCount; ++i)
    {
        if (r.entities[i].type == Fio::EntityType::Circle)
        {
            hasCircle = true;
            // 模型空间图元不属于任何群组
            EXPECT_EQ(r.entities[i].groupSourceId, 0u);
            EXPECT_NEAR(r.entities[i].circle.r, 3.0, 1e-9);
        }
        if (r.entities[i].type == Fio::EntityType::Line)
        {
            hasLine = true;
            EXPECT_NE(r.entities[i].groupSourceId, 0u);
        }
    }
    EXPECT_TRUE(hasCircle);
    EXPECT_TRUE(hasLine);
    removeFile(path);
}

TEST(DxfBlockTest, MirroredInsertKeepsCircleAsCircle)
{
    // 负缩放（镜像）是等比相似变换，圆仍应是圆，不能被升格成椭圆
    std::string blocks;
    blocks += "0\nBLOCK\n2\nCIR\n70\n0\n10\n0.0\n20\n0.0\n30\n0.0\n3\nCIR\n1\n\n";
    blocks += "0\nCIRCLE\n8\n0\n10\n4.0\n20\n0.0\n30\n0.0\n40\n2.0\n";
    blocks += "0\nENDBLK\n";

    const std::string path = writeDxf("apr_dxf_block_mirror.dxf", blocks, insertOf("CIR", 0.0, 0.0, -1.0, 1.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].type, Fio::EntityType::Circle);
    EXPECT_NEAR(r.entities[0].circle.cx, -4.0, 1e-9);
    EXPECT_NEAR(r.entities[0].circle.r, 2.0, 1e-9);
    removeFile(path);
}

TEST(DxfBlockTest, NonUniformScaleTurnsCircleIntoEllipse)
{
    std::string blocks;
    blocks += "0\nBLOCK\n2\nCIR\n70\n0\n10\n0.0\n20\n0.0\n30\n0.0\n3\nCIR\n1\n\n";
    blocks += "0\nCIRCLE\n8\n0\n10\n0.0\n20\n0.0\n30\n0.0\n40\n2.0\n";
    blocks += "0\nENDBLK\n";

    const std::string path = writeDxf("apr_dxf_block_ellipse.dxf", blocks, insertOf("CIR", 0.0, 0.0, 3.0, 1.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_EQ(r.entities[0].type, Fio::EntityType::Ellipse);
    EXPECT_NEAR(r.entities[0].ellipse.rx, 6.0, 1e-9);
    EXPECT_NEAR(r.entities[0].ellipse.ry, 2.0, 1e-9);
    removeFile(path);
}

// ---- 2026-11-22 块引用几何/图层修复回归 ----

namespace
{
    uint32_t blockLayerIdByName(const Fio::FioParseResult& r, const char* name)
    {
        for (uint32_t i = 0; i < r.layerCount; ++i)
        {
            if (std::strcmp(r.layers[i].name, name) == 0)
            {
                return r.layers[i].sourceId;
            }
        }
        return 0u;
    }

    /// IR 椭圆在参数 t 处的点（与 Engine 的 pointOnEllipse 同一公式）
    void ellipsePoint(const Fio::EntityInfo& e, double t, double& x, double& y)
    {
        const double cr = std::cos(e.ellipse.rot);
        const double sr = std::sin(e.ellipse.rot);
        const double lx = e.ellipse.rx * std::cos(t);
        const double ly = e.ellipse.ry * std::sin(t);
        x = e.ellipse.cx + lx * cr - ly * sr;
        y = e.ellipse.cy + lx * sr + ly * cr;
    }
}  // namespace

TEST(DxfBlockTest, NestedInsertOnLayerZeroInheritsOuterInsertLayer)
{
    // OUTER 里引用 INNER 的 INSERT 在图层 "0"；顶层 OUTER 引用在图层 "PARTS"。
    // DXF 规则：图层 "0" 随引用方走，且对嵌套逐层成立 —— INNER 的直线最终应落在 "PARTS"。
    std::string blocks = blockWithLine("INNER");
    blocks += "0\nBLOCK\n2\nOUTER\n70\n0\n10\n0.0\n20\n0.0\n30\n0.0\n3\nOUTER\n1\n\n";
    blocks += insertOf("INNER", 5.0, 0.0);
    blocks += "0\nENDBLK\n";

    std::string top = insertOf("OUTER", 0.0, 0.0);
    const std::string layerZero = "8\n0\n";
    top.replace(top.find(layerZero), layerZero.size(), "8\nPARTS\n");

    const std::string path = writeDxf("apr_dxf_block_nested_layer.dxf", blocks, top);
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    const uint32_t partsId = blockLayerIdByName(r, "PARTS");
    ASSERT_NE(partsId, 0u);
    EXPECT_EQ(r.entities[0].layerSourceId, partsId);
    removeFile(path);
}

TEST(DxfBlockTest, InsertWithNegativeExtrusionIsMirrored)
{
    // INSERT 的插入点在 OCS：挤出 (0,0,-1)（AutoCAD 镜像过的块引用）时 X 取反
    std::string top = insertOf("BLK", 100.0, 0.0);
    top += "210\n0.0\n220\n0.0\n230\n-1.0\n";

    const std::string path = writeDxf("apr_dxf_block_insert_negz.dxf", blockWithLine("BLK"), top);
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    EXPECT_NEAR(r.entities[0].line.x1, -100.0, 1e-6);
    EXPECT_NEAR(r.entities[0].line.x2, -110.0, 1e-6);
    EXPECT_NEAR(r.entities[0].line.y1, 0.0, 1e-6);
    removeFile(path);
}

TEST(DxfBlockTest, MirroredInsertKeepsRotatedEllipticArcInPlace)
{
    // 块内：圆心 (4,0)、长轴 (2,2)（45°）、ratio 0.5、参数 0→π/2 的椭圆弧；INSERT 以 sx=-1 镜像。
    // 旧实现 rot += xf.rotation()、只互换端点：方向与弧段都错。这里直接校验两个端点落点。
    std::string blocks;
    blocks += "0\nBLOCK\n2\nELL\n70\n0\n10\n0.0\n20\n0.0\n30\n0.0\n3\nELL\n1\n\n";
    blocks += "0\nELLIPSE\n8\n0\n10\n4.0\n20\n0.0\n30\n0.0\n11\n2.0\n21\n2.0\n31\n0.0\n";
    blocks += "40\n0.5\n41\n0.0\n42\n1.5707963267948966\n";
    blocks += "0\nENDBLK\n";

    const std::string path =
        writeDxf("apr_dxf_block_mirror_ellipse.dxf", blocks, insertOf("ELL", 0.0, 0.0, -1.0, 1.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Ellipse);

    // 原弧端点：t=0 → (6,2)，t=π/2 → (3,1)；镜像后应为 (-6,2) 与 (-3,1)
    double x = 0.0, y = 0.0;
    ellipsePoint(e, e.ellipse.sa, x, y);
    EXPECT_NEAR(x, -3.0, 1e-6);
    EXPECT_NEAR(y, 1.0, 1e-6);
    ellipsePoint(e, e.ellipse.ea, x, y);
    EXPECT_NEAR(x, -6.0, 1e-6);
    EXPECT_NEAR(y, 2.0, 1e-6);
    // 弧段中点也必须在镜像位置（排除「端点对、走的是补弧」）
    const double mid = 0.5 * (e.ellipse.sa + e.ellipse.ea);
    ellipsePoint(e, mid, x, y);
    const double c45 = std::cos(0.7853981633974483);
    // 原中点 t=π/4：(4,0) + 2√2·cos45·(c45,c45) + √2·sin45·(-c45,c45)
    const double ox = 4.0 + 2.0 * std::sqrt(2.0) * c45 * c45 - std::sqrt(2.0) * c45 * c45;
    const double oy = 2.0 * std::sqrt(2.0) * c45 * c45 + std::sqrt(2.0) * c45 * c45;
    EXPECT_NEAR(x, -ox, 1e-6);
    EXPECT_NEAR(y, oy, 1e-6);
    removeFile(path);
}

TEST(DxfBlockTest, NonUniformScaledArcInRotatedInsertKeepsItsSide)
{
    // 块内圆弧：圆心 (0,0)、r=2、0°→90°；INSERT sx=3, sy=1、旋转 180°。
    // 正确结果：端点 (2,0)→(-6,0)、(0,2)→(0,-2)。旧实现按 xf.a 的符号判镜像，
    // 旋转超过 90° 时参数整体偏 π，弧跑到对侧。
    std::string blocks;
    blocks += "0\nBLOCK\n2\nARC1\n70\n0\n10\n0.0\n20\n0.0\n30\n0.0\n3\nARC1\n1\n\n";
    blocks += "0\nARC\n8\n0\n10\n0.0\n20\n0.0\n30\n0.0\n40\n2.0\n50\n0.0\n51\n90.0\n";
    blocks += "0\nENDBLK\n";

    const std::string path =
        writeDxf("apr_dxf_block_scaled_arc.dxf", blocks, insertOf("ARC1", 0.0, 0.0, 3.0, 1.0, 180.0));
    ASSERT_FALSE(path.empty());

    Fio::DxfParser parser;
    const Fio::FioParseResult r = parser.parseToIR(path.c_str());
    ASSERT_EQ(r.entityCount, 1u);
    const Fio::EntityInfo& e = r.entities[0];
    ASSERT_EQ(e.type, Fio::EntityType::Ellipse);

    double x = 0.0, y = 0.0;
    ellipsePoint(e, e.ellipse.sa, x, y);
    EXPECT_NEAR(x, -6.0, 1e-6);
    EXPECT_NEAR(y, 0.0, 1e-6);
    ellipsePoint(e, e.ellipse.ea, x, y);
    EXPECT_NEAR(x, 0.0, 1e-6);
    EXPECT_NEAR(y, -2.0, 1e-6);
    removeFile(path);
}
