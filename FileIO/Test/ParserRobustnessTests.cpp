// 解析器公共契约与畸形输入健壮性测试。
//
// 所有解析器均通过 FileParserFactory 创建，避免依赖具体解析器的导出符号。
// 每个解析调用在死亡测试子进程中执行：正常返回且 IR 符合预期时以 0 退出；
// 崩溃、捕获到异常或图元数不符合预期时以非零状态退出。这样单个崩溃不会
// 中断同一测试程序中的其余用例，也能保留可复现的失败输入。

#include <gtest/gtest.h>

#include "FileIO/FileFormat.h"
#include "FileIO/FileParserFactory.h"
#include "FileIO/FioTypes.h"
#include "FileIO/IFileParser.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
    constexpr std::uint32_t kAnyVertexCount = std::numeric_limits<std::uint32_t>::max();

    std::filesystem::path robustnessTempPath(std::string_view extension)
    {
        static std::atomic<std::uint64_t> sequence{ 0 };
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::uint64_t id = sequence.fetch_add(1, std::memory_order_relaxed);
        std::string fileName =
            "fio_parser_robustness_" + std::to_string(stamp) + "_" + std::to_string(id) + ".";
        fileName.append(extension);
        return std::filesystem::temp_directory_path() / fileName;
    }

    // 临时文件守卫：正常结束、断言提前返回或异常展开时均尝试删除文件。
    class RobustnessTempFile
    {
    public:
        explicit RobustnessTempFile(std::string_view extension)
            : m_path(robustnessTempPath(extension))
        {
        }

        ~RobustnessTempFile()
        {
            std::error_code ec;
            std::filesystem::remove(m_path, ec);
        }

        RobustnessTempFile(const RobustnessTempFile&) = delete;
        RobustnessTempFile& operator=(const RobustnessTempFile&) = delete;

        std::string pathString() const
        {
            return m_path.string();
        }

        void removeIfExists() const
        {
            std::error_code ec;
            std::filesystem::remove(m_path, ec);
        }

        bool writeText(std::string_view content) const
        {
            std::ofstream out(m_path, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                return false;
            }
            if (!content.empty())
            {
                out.write(content.data(), static_cast<std::streamsize>(content.size()));
            }
            out.close();
            return !out.fail();
        }

        bool writeBinary(const std::vector<std::uint8_t>& bytes) const
        {
            std::ofstream out(m_path, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                return false;
            }
            if (!bytes.empty())
            {
                out.write(reinterpret_cast<const char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()));
            }
            out.close();
            return !out.fail();
        }

    private:
        std::filesystem::path m_path;
    };

    void appendLittleEndianU32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8)
        {
            bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
        }
    }

    void parseChildAndExit(Fio::FileFormat format,
        const char* filePath,
        std::uint32_t expectedEntities,
        std::uint32_t expectedFirstVertexCount,
        const char* operation)
    {
        auto& factory = Fio::FileParserFactory::instance();
        Fio::IFileParser* parser = factory.createParser(format);
        if (parser == nullptr)
        {
            std::fprintf(stderr,
                "[ParserRobustness] format=%d operation=%s: parser creation returned nullptr\n",
                static_cast<int>(format),
                operation);
            std::_Exit(90);
        }

        std::fprintf(stderr,
            "[ParserRobustness] begin format=%d operation=%s path=%s\n",
            static_cast<int>(format),
            operation,
            filePath != nullptr ? filePath : "(null)");

        std::uint32_t entityCount = 0;
        std::uint32_t firstVertexCount = 0;
        bool hasFirstEntity = false;
        try
        {
            const Fio::FioParseResult result = parser->parseToIR(filePath);
            entityCount = result.entityCount;
            if (entityCount > 0 && result.entities != nullptr)
            {
                hasFirstEntity = true;
                firstVertexCount = result.entities[0].vertexCount;
            }
        }
        catch (const std::exception& ex)
        {
            std::fprintf(stderr,
                "[ParserRobustness] format=%d operation=%s path=%s: std::exception: %s\n",
                static_cast<int>(format),
                operation,
                filePath != nullptr ? filePath : "(null)",
                ex.what());
            factory.destroyParser(parser);
            std::_Exit(93);
        }
        catch (...)
        {
            std::fprintf(stderr,
                "[ParserRobustness] format=%d operation=%s path=%s: unknown exception\n",
                static_cast<int>(format),
                operation,
                filePath != nullptr ? filePath : "(null)");
            factory.destroyParser(parser);
            std::_Exit(94);
        }

        factory.destroyParser(parser);

        bool satisfied = entityCount == expectedEntities;
        if (entityCount > 0 && !hasFirstEntity)
        {
            satisfied = false;
        }
        if (expectedFirstVertexCount != kAnyVertexCount && entityCount > 0 &&
            (!hasFirstEntity || firstVertexCount != expectedFirstVertexCount))
        {
            satisfied = false;
        }

        if (!satisfied)
        {
            std::fprintf(stderr,
                "[ParserRobustness] format=%d operation=%s path=%s: entityCount=%u, "
                "firstVertexCount=%u, expectedEntities=%u, expectedFirstVertices=%u\n",
                static_cast<int>(format),
                operation,
                filePath != nullptr ? filePath : "(null)",
                entityCount,
                firstVertexCount,
                expectedEntities,
                expectedFirstVertexCount);
            std::_Exit(91);
        }

        std::_Exit(0);
    }

    void expectParseOutcome(Fio::FileFormat format,
        const char* filePath,
        std::uint32_t expectedEntities,
        std::uint32_t expectedFirstVertexCount,
        const char* operation)
    {
        SCOPED_TRACE(operation);
        EXPECT_EXIT(parseChildAndExit(
                        format, filePath, expectedEntities, expectedFirstVertexCount, operation),
            ::testing::ExitedWithCode(0),
            "");
    }

    void expectEmptyParse(Fio::FileFormat format, const char* filePath, const char* operation)
    {
        expectParseOutcome(format, filePath, 0, kAnyVertexCount, operation);
    }

    bool parserAvailable(Fio::FileFormat format)
    {
        return Fio::FileParserFactory::instance().hasParser(format);
    }

    void verifyMissingPath(Fio::FileFormat format, const std::string& extension)
    {
        RobustnessTempFile missingFile(extension);
        missingFile.removeIfExists();
        const std::string missingPath = missingFile.pathString();
        expectEmptyParse(format, missingPath.c_str(), "nonexistent file");
    }
}  // namespace

#define FIO_ROBUSTNESS_PATH_TESTS(TestName, FormatValue, Extension)                                                \
    TEST(ParserRobustnessTest, TestName##NullPathReturnsEmptyIR)                                                   \
    {                                                                                                              \
        if (!parserAvailable(FormatValue))                                                                         \
        {                                                                                                          \
            GTEST_SKIP() << "This format is not registered in the current build";                                                                                                \
        }                                                                                                          \
        expectEmptyParse(FormatValue, nullptr, "parseToIR(nullptr)");                                              \
    }                                                                                                              \
                                                                                                                   \
    TEST(ParserRobustnessTest, TestName##EmptyPathReturnsEmptyIR)                                                  \
    {                                                                                                              \
        if (!parserAvailable(FormatValue))                                                                         \
        {                                                                                                          \
            GTEST_SKIP() << "This format is not registered in the current build";                                                                                                \
        }                                                                                                          \
        expectEmptyParse(FormatValue, "", "parseToIR(\"\")");                                                     \
    }                                                                                                              \
                                                                                                                   \
    TEST(ParserRobustnessTest, TestName##MissingFileReturnsEmptyIR)                                                \
    {                                                                                                              \
        if (!parserAvailable(FormatValue))                                                                         \
        {                                                                                                          \
            GTEST_SKIP() << "This format is not registered in the current build";                                                                                                \
        }                                                                                                          \
        verifyMissingPath(FormatValue, Extension);                                                                 \
    }

FIO_ROBUSTNESS_PATH_TESTS(Dxf, Fio::FileFormat::DXF, "dxf")
FIO_ROBUSTNESS_PATH_TESTS(Plt, Fio::FileFormat::PLT, "plt")
FIO_ROBUSTNESS_PATH_TESTS(Svg, Fio::FileFormat::SVG, "svg")
FIO_ROBUSTNESS_PATH_TESTS(Ug, Fio::FileFormat::UG, "igs")
FIO_ROBUSTNESS_PATH_TESTS(Step, Fio::FileFormat::STEP, "step")
FIO_ROBUSTNESS_PATH_TESTS(Obj, Fio::FileFormat::OBJ, "obj")
FIO_ROBUSTNESS_PATH_TESTS(Stl, Fio::FileFormat::STL, "stl")
#if FILEIO_NATIVE
FIO_ROBUSTNESS_PATH_TESTS(Native, Fio::FileFormat::Native, "apr")
FIO_ROBUSTNESS_PATH_TESTS(Native3D, Fio::FileFormat::Native3D, "apr3d")
#endif

// PDF/AI 仅验证不存在文件的前置失败分支，不进入外部工具检测与转换流程。
TEST(ParserRobustnessTest, PdfMissingFileReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::PDF))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    verifyMissingPath(Fio::FileFormat::PDF, "pdf");
}

TEST(ParserRobustnessTest, AiMissingFileReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::AI))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    verifyMissingPath(Fio::FileFormat::AI, "ai");
}

TEST(ParserRobustnessTest, ObjEmptyFileReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::OBJ))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("obj");
    ASSERT_TRUE(file.writeText(""));
    expectEmptyParse(Fio::FileFormat::OBJ, file.pathString().c_str(), "empty OBJ");
}

TEST(ParserRobustnessTest, ObjCommentsOnlyReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::OBJ))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("obj");
    ASSERT_TRUE(file.writeText("# only a comment\n\n# another comment\n"));
    expectEmptyParse(Fio::FileFormat::OBJ, file.pathString().c_str(), "comments-only OBJ");
}

TEST(ParserRobustnessTest, ObjFaceWithoutVerticesReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::OBJ))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("obj");
    ASSERT_TRUE(file.writeText("f 1 2 3\n"));
    expectEmptyParse(Fio::FileFormat::OBJ, file.pathString().c_str(), "OBJ face without v records");
}

TEST(ParserRobustnessTest, ObjNegativeOutOfRangeIndexReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::OBJ))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("obj");
    ASSERT_TRUE(file.writeText("v 0 0 0\nv 1 0 0\nv 0 1 0\nf -99 -2 -1\n"));
    expectEmptyParse(Fio::FileFormat::OBJ, file.pathString().c_str(),
        "negative out-of-range OBJ index");
}

TEST(ParserRobustnessTest, ObjInvalidFaceNumbersReturnEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::OBJ))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("obj");
    ASSERT_TRUE(file.writeText("v 0 0 0\nv 1 0 0\nv 0 1 0\nf not-a-number 2 3\n"));
    expectEmptyParse(Fio::FileFormat::OBJ, file.pathString().c_str(), "invalid OBJ face number");
}

TEST(ParserRobustnessTest, StlEmptyFileReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::STL))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("stl");
    ASSERT_TRUE(file.writeBinary({}));
    expectEmptyParse(Fio::FileFormat::STL, file.pathString().c_str(), "empty STL");
}

TEST(ParserRobustnessTest, StlTruncatedBinaryReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::STL))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }

    std::vector<std::uint8_t> bytes(80, static_cast<std::uint8_t>(' '));
    appendLittleEndianU32(bytes, 1);
    bytes.insert(bytes.end(), 20, static_cast<std::uint8_t>(0x7F));

    RobustnessTempFile file("stl");
    ASSERT_TRUE(file.writeBinary(bytes));
    expectEmptyParse(Fio::FileFormat::STL, file.pathString().c_str(), "truncated binary STL");
}

TEST(ParserRobustnessTest, StlCorruptAsciiReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::STL))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("stl");
    ASSERT_TRUE(file.writeText("solid broken\n"
                               "facet normal 0 0 not-a-number\n"
                               "  outer loop\n"
                               "    vertex 0 0\n"
                               "    vertex 1 0 0\n"
                               "    vertex 0 1 0\n"
                               "  endloop\n"
                               "endfacet\n"
                               "endsolid broken\n"));
    expectEmptyParse(Fio::FileFormat::STL, file.pathString().c_str(), "corrupt ASCII STL");
}

TEST(ParserRobustnessTest, PltEmptyFileReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::PLT))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("plt");
    ASSERT_TRUE(file.writeText(""));
    expectEmptyParse(Fio::FileFormat::PLT, file.pathString().c_str(), "empty PLT");
}

TEST(ParserRobustnessTest, PltUnknownCommandReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::PLT))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("plt");
    ASSERT_TRUE(file.writeText("IN;ZZ10,20;\n"));
    expectEmptyParse(Fio::FileFormat::PLT, file.pathString().c_str(), "unknown PLT command");
}

#define FIO_ROBUSTNESS_PLT_INCOMPLETE_TEST(TestName, Hpgl, Description)                                             \
    TEST(ParserRobustnessTest, Plt##TestName##ReturnsEmptyIR)                                                      \
    {                                                                                                              \
        if (!parserAvailable(Fio::FileFormat::PLT))                                                               \
        {                                                                                                          \
            GTEST_SKIP() << "This format is not registered in the current build";                                                                                                \
        }                                                                                                          \
        RobustnessTempFile file("plt");                                                                            \
        ASSERT_TRUE(file.writeText(Hpgl));                                                                         \
        expectEmptyParse(Fio::FileFormat::PLT, file.pathString().c_str(), Description);                           \
    }

FIO_ROBUSTNESS_PLT_INCOMPLETE_TEST(IncompletePu, "IN;PU10;\n", "incomplete PU")
FIO_ROBUSTNESS_PLT_INCOMPLETE_TEST(IncompletePd, "IN;PU0,0;PD10;\n", "incomplete PD")
FIO_ROBUSTNESS_PLT_INCOMPLETE_TEST(IncompletePa, "IN;PU0,0;PD;PA10;\n", "incomplete PA")
FIO_ROBUSTNESS_PLT_INCOMPLETE_TEST(IncompleteAa, "IN;PU10,0;PD;AA0,0;\n", "incomplete AA")
FIO_ROBUSTNESS_PLT_INCOMPLETE_TEST(IncompleteCi, "IN;PU10,0;PD;CI;\n", "incomplete CI")

TEST(ParserRobustnessTest, PltValidPolylineProducesOneThreeVertexEntity)
{
    if (!parserAvailable(Fio::FileFormat::PLT))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("plt");
    ASSERT_TRUE(file.writeText("IN;PU;PA0,0;PD;PA100,0;PA100,100;\n"));
    expectParseOutcome(
        Fio::FileFormat::PLT, file.pathString().c_str(), 1, 3, "valid IN/PU/PA/PD polyline");
}

TEST(ParserRobustnessTest, SvgEmptyXmlReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::SVG))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("svg");
    ASSERT_TRUE(file.writeText("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"));
    expectEmptyParse(Fio::FileFormat::SVG, file.pathString().c_str(), "empty XML document");
}

TEST(ParserRobustnessTest, SvgWithoutGraphicsReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::SVG))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("svg");
    ASSERT_TRUE(file.writeText("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">"
                               "<title>no geometry</title><desc>metadata only</desc></svg>\n"));
    expectEmptyParse(Fio::FileFormat::SVG, file.pathString().c_str(), "SVG without graphics");
}

TEST(ParserRobustnessTest, SvgMalformedXmlReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::SVG))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("svg");
    ASSERT_TRUE(file.writeText("<svg xmlns=\"http://www.w3.org/2000/svg\">"
                               "<path d=\"M10,10 L90,10 L90,90\""));
    expectEmptyParse(Fio::FileFormat::SVG, file.pathString().c_str(), "malformed SVG XML");
}

TEST(ParserRobustnessTest, SvgUnknownElementsReturnEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::SVG))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("svg");
    ASSERT_TRUE(file.writeText("<svg xmlns=\"http://www.w3.org/2000/svg\">"
                               "<unknown-element value=\"1\"/><another-unknown><child/></another-unknown>"
                               "</svg>\n"));
    expectEmptyParse(Fio::FileFormat::SVG, file.pathString().c_str(), "SVG unknown elements");
}

TEST(ParserRobustnessTest, SvgOnlyDefsReturnsEmptyIR)
{
    if (!parserAvailable(Fio::FileFormat::SVG))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("svg");
    ASSERT_TRUE(file.writeText("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">"
                               "<defs><g id=\"definition\"><path d=\"M10,10 L90,10 L90,90\"/></g></defs>"
                               "</svg>\n"));
    expectEmptyParse(Fio::FileFormat::SVG, file.pathString().c_str(), "SVG containing only defs");
}

TEST(ParserRobustnessTest, SvgStrokedLineProducesEntity)
{
    if (!parserAvailable(Fio::FileFormat::SVG))
    {
        GTEST_SKIP() << "This format is not registered in the current build";
    }
    RobustnessTempFile file("svg");
    ASSERT_TRUE(file.writeText("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 100\">"
                               "<line x1=\"10\" y1=\"10\" x2=\"90\" y2=\"90\" "
                               "fill=\"none\" stroke=\"#000000\" stroke-width=\"2\"/>"
                               "</svg>\n"));
    expectParseOutcome(
        Fio::FileFormat::SVG, file.pathString().c_str(), 1, kAnyVertexCount, "stroked SVG line");
}
