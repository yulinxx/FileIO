// PDF/AI 的格式校验、外部工具集成边界，以及 STEP 未启用时的明确失败契约。

#include <gtest/gtest.h>

#include "FileIO/FileParserFactory.h"
#include "FileIO/IFileParser.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    std::string contractTempPath(const std::string& name)
    {
        return (std::filesystem::temp_directory_path() / name).string();
    }

    bool writeContractFile(const std::string& path, const std::string& content)
    {
        std::ofstream out(path, std::ios::binary);
        if (!out)
        {
            return false;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        return out.good();
    }

    bool pdftocairoAvailable()
    {
#ifdef _WIN32
        return std::system("where pdftocairo >nul 2>nul") == 0;
#else
        return std::system("command -v pdftocairo >/dev/null 2>&1") == 0;
#endif
    }

    // 生成只含一条矢量直线的单页 PDF，并正确记录 xref 偏移。
    std::string makeVectorPdf()
    {
        std::string pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
        std::vector<size_t> offsets(6, 0);
        auto appendObject = [&](int number, const std::string& body) {
            offsets[static_cast<size_t>(number)] = pdf.size();
            pdf += std::to_string(number) + " 0 obj\n" + body + "\nendobj\n";
        };

        appendObject(1, "<< /Type /Catalog /Pages 2 0 R >>");
        appendObject(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
        appendObject(3,
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] "
            "/Resources << >> /Contents 4 0 R >>");
        const std::string stream = "0 0 0 RG 2 w 10 10 m 90 80 l S\n";
        appendObject(4, "<< /Length " + std::to_string(stream.size()) + " >>\nstream\n" + stream + "endstream");
        appendObject(5, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");

        const size_t xref = pdf.size();
        pdf += "xref\n0 6\n0000000000 65535 f \n";
        for (int i = 1; i <= 5; ++i)
        {
            char entry[32] = {};
            std::snprintf(entry, sizeof(entry), "%010zu 00000 n \n", offsets[static_cast<size_t>(i)]);
            pdf += entry;
        }
        pdf += "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
        return pdf;
    }
}  // namespace

TEST(PdfAiContractTest, InvalidAndMissingSourcesAreRejectedBeforeConversion)
{
    const std::string invalidPdf = contractTempPath("apr_contract_invalid.pdf");
    const std::string invalidAi = contractTempPath("apr_contract_invalid.ai");
    const std::string postScriptAi = contractTempPath("apr_contract_ps.ai");
    ASSERT_TRUE(writeContractFile(invalidPdf, "not a pdf"));
    ASSERT_TRUE(writeContractFile(invalidAi, "not an ai"));
    ASSERT_TRUE(writeContractFile(postScriptAi, "%!PS-Adobe-3.0\n%%EOF\n"));

    auto& factory = Fio::FileParserFactory::instance();
    for (Fio::FileFormat format : { Fio::FileFormat::PDF, Fio::FileFormat::AI })
    {
        Fio::IFileParser* parser = factory.createParser(format);
        ASSERT_NE(parser, nullptr);
        EXPECT_EQ(parser->parseToIR(nullptr).entityCount, 0u);
        EXPECT_EQ(parser->parseToIR("").entityCount, 0u);
        EXPECT_EQ(parser->parseToIR(invalidPdf.c_str()).entityCount, 0u);
        EXPECT_EQ(parser->parseToIR(invalidAi.c_str()).entityCount, 0u);
        EXPECT_EQ(parser->parseToIR(postScriptAi.c_str()).entityCount, 0u);
        EXPECT_EQ(parser->parseToIR(contractTempPath("apr_missing.pdf").c_str()).entityCount, 0u);
        factory.destroyParser(parser);
    }

    std::filesystem::remove(invalidPdf);
    std::filesystem::remove(invalidAi);
    std::filesystem::remove(postScriptAi);
}

TEST(PdfAiContractTest, VectorPdfAndPdfCompatibleAiImportWhenConverterIsAvailable)
{
    if (!pdftocairoAvailable())
    {
        GTEST_SKIP() << "pdftocairo is unavailable; the successful conversion path requires a deployed environment";
    }

    const std::string path = contractTempPath("apr_contract_vector.pdf");
    ASSERT_TRUE(writeContractFile(path, makeVectorPdf()));
    auto& factory = Fio::FileParserFactory::instance();
    for (const auto& [format, sourceFormat] : {
             std::make_pair(Fio::FileFormat::PDF, "PDF"),
             std::make_pair(Fio::FileFormat::AI, "Adobe Illustrator"),
         })
    {
        Fio::IFileParser* parser = factory.createParser(format);
        ASSERT_NE(parser, nullptr);
        const Fio::FioParseResult result = parser->parseToIR(path.c_str());
        EXPECT_GT(result.entityCount, 0u)
            << "format=" << static_cast<int>(format)
            << " lastError=" << (parser->lastError() ? parser->lastError() : "");
        if (result.entityCount > 0)
        {
            EXPECT_STREQ(result.sourceFormat, sourceFormat);
        }
        factory.destroyParser(parser);
    }
    std::filesystem::remove(path);
}

TEST(StepContractTest, ConfigurationMatchesStepImplementationBehavior)
{
    Fio::IFileParser* parser = Fio::FileParserFactory::instance().createParser(Fio::FileFormat::STEP);
    ASSERT_NE(parser, nullptr);

    const std::string path = contractTempPath("apr_contract_step.stp");
    ASSERT_TRUE(writeContractFile(path, "ISO-10303-21;\nEND-ISO-10303-21;\n"));
    const Fio::FioParseResult result = parser->parseToIR(path.c_str());
    const std::string error = parser->lastError() ? parser->lastError() : "";
    EXPECT_EQ(result.entityCount, 0u);
#ifdef FILEIO_HAS_GEOMODELCORE
    EXPECT_EQ(error.find("not implemented"), std::string::npos) << error;
#else
    EXPECT_NE(error.find("not implemented"), std::string::npos) << error;
    EXPECT_NE(error.find("STEP"), std::string::npos);
    EXPECT_GT(result.warningCount, 0u);
#endif
    Fio::FileParserFactory::instance().destroyParser(parser);
    std::filesystem::remove(path);
}
