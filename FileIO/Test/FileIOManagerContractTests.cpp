// FileIOManager / FormatRegistry / 工厂的公开 ABI 契约测试。
//
// 这些用例不依赖具体 CAD 样例，重点固定：缓冲区长度语义、错误文本截断、
// 回调上下文、SVG 选项下发、格式元信息以及工厂创建/销毁约定。

#include <gtest/gtest.h>

#include "DxfTestUtils.h"
#include "FileIO/FileIOManager.h"
#include "FileIO/FileParserFactory.h"
#include "FileIO/FileWriterFactory.h"
#include "FileIO/FormatRegistry.h"
#include "FileIO/IFileParser.h"
#include "FileIO/IFileWriter.h"
#include "FileIO/Writers/DxfFileWriter.h"
#include "FileIO/Writers/PltWriter.h"
#include "FileIO/Writers/SvgWriter.h"
#include "FileIO/Writers/UgWriter.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
    constexpr Fio::FileFormat kThrowingParserFormat = static_cast<Fio::FileFormat>(10001);
    constexpr Fio::FileFormat kThrowingUnknownParserFormat = static_cast<Fio::FileFormat>(10002);
    constexpr Fio::FileFormat kIncompatibleWriterFormat = static_cast<Fio::FileFormat>(10003);

    class ThrowingParser : public Fio::IFileParser
    {
    public:
        explicit ThrowingParser(bool unknown)
            : m_unknown(unknown)
        {
        }

        Fio::FileFormat format() const override
        {
            return m_unknown ? kThrowingUnknownParserFormat : kThrowingParserFormat;
        }

        void forEachSupportedExtension(void (*)(const char*, void*), void*) const override {}

        size_t formatName(char*, size_t) const override
        {
            return 0;
        }

        Fio::FioParseResult parseToIRWithProgress(const char*, Fio::ParseProgressCallback, void*) override
        {
            if (m_unknown)
            {
                throw 42;
            }
            throw std::runtime_error("intentional parser failure");
        }

    private:
        bool m_unknown = false;
    };

    class MetadataOnlyWriter : public Fio::IFileWriter
    {
    public:
        Fio::FileFormat format() const override
        {
            return kIncompatibleWriterFormat;
        }

        size_t formatName(char*, size_t) const override
        {
            return 0;
        }

        size_t defaultExtension(char*, size_t) const override
        {
            return 0;
        }
    };

    Fio::IFileParser* createThrowingParser()
    {
        return new ThrowingParser(false);
    }

    Fio::IFileParser* createThrowingUnknownParser()
    {
        return new ThrowingParser(true);
    }

    Fio::IFileWriter* createMetadataOnlyWriter()
    {
        return new MetadataOnlyWriter();
    }

    struct CallbackRecord
    {
        int calls = 0;
        bool success = false;
        std::string path;
    };

    void recordImport(const char* filePath, bool success, void* ctx)
    {
        auto* record = static_cast<CallbackRecord*>(ctx);
        ++record->calls;
        record->success = success;
        record->path = filePath ? filePath : "";
    }

    void recordExport(const char* filePath, bool success, void* ctx)
    {
        auto* record = static_cast<CallbackRecord*>(ctx);
        ++record->calls;
        record->success = success;
        record->path = filePath ? filePath : "";
    }

    struct ProgressRecord
    {
        int calls = 0;
        float last = -1.0f;
    };

    void recordProgress(float progress, void* ctx)
    {
        auto* record = static_cast<ProgressRecord*>(ctx);
        ++record->calls;
        record->last = progress;
    }

    std::string writeSvg(const std::string& fileName, bool fillOnly)
    {
        const auto path = std::filesystem::temp_directory_path() / fileName;
        std::ofstream out(path, std::ios::binary);
        if (!out)
        {
            return {};
        }
        out << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 20 20\">";
        if (fillOnly)
        {
            out << "<rect x=\"0\" y=\"0\" width=\"10\" height=\"10\" fill=\"#ff0000\"/>";
        }
        else
        {
            out << "<path d=\"M0,0 L10,0\" fill=\"none\" stroke=\"#000000\"/>";
        }
        out << "</svg>";
        out.close();
        return path.string();
    }

    template <typename Writer>
    void expectWriterMetadata(Fio::FileFormat format, const char* name, const char* extension)
    {
        Writer writer;
        EXPECT_EQ(writer.format(), format);

        char buffer[64] = {};
        const size_t nameLength = writer.formatName(nullptr, 0);
        EXPECT_EQ(nameLength, std::strlen(name));
        EXPECT_EQ(writer.formatName(buffer, nameLength + 1), nameLength);
        EXPECT_STREQ(buffer, name);

        const size_t extensionLength = writer.defaultExtension(nullptr, 0);
        EXPECT_EQ(extensionLength, std::strlen(extension));
        char extensionBuffer[8] = {};
        EXPECT_EQ(writer.defaultExtension(extensionBuffer, extensionLength + 1), extensionLength);
        EXPECT_STREQ(extensionBuffer, extension);
    }
}  // namespace

TEST(FormatRegistryContractTest, ExtensionDetectionAcceptsOptionalLeadingDot)
{
    auto& registry = Fio::FormatRegistry::instance();
    EXPECT_EQ(registry.detectFormatByExtension("DXF"), Fio::FileFormat::DXF);
    EXPECT_EQ(registry.detectFormatByExtension(".dxf"), Fio::FileFormat::Unknown);
    EXPECT_EQ(registry.detectFormatByExtension(nullptr), Fio::FileFormat::Unknown);
    EXPECT_EQ(registry.detectFormatByExtension(""), Fio::FileFormat::Unknown);
    EXPECT_EQ(registry.detectFormatByExtension("unknown"), Fio::FileFormat::Unknown);

    EXPECT_EQ(registry.detectFormat("drawing.DxF"), Fio::FileFormat::DXF);
    EXPECT_EQ(registry.detectFormat(".dxf"), Fio::FileFormat::DXF);
}

TEST(FormatRegistryContractTest, FiltersContainLabelAndEveryWildcard)
{
    auto& registry = Fio::FormatRegistry::instance();
    const char* dxf = registry.importFilter(Fio::FileFormat::DXF);
    ASSERT_NE(dxf, nullptr);
    EXPECT_STREQ(dxf, "DXF Files (*.dxf)");
    EXPECT_STREQ(registry.exportFilter(Fio::FileFormat::DXF), dxf);

    const char* plt = registry.importFilter(Fio::FileFormat::PLT);
    ASSERT_NE(plt, nullptr);
    EXPECT_NE(std::string(plt).find("*.plt"), std::string::npos);
    EXPECT_NE(std::string(plt).find("*.hpgl"), std::string::npos);
    EXPECT_STREQ(registry.exportFilter(Fio::FileFormat::PLT), plt);

    EXPECT_EQ(registry.importFilter(Fio::FileFormat::Unknown), nullptr);
    EXPECT_EQ(registry.exportFilter(Fio::FileFormat::Unknown), nullptr);
    EXPECT_EQ(registry.importFilter(static_cast<Fio::FileFormat>(9999)), nullptr);
}

TEST(FormatRegistryContractTest, ImportVisitorHandlesNullAndForwardsContext)
{
    auto& registry = Fio::FormatRegistry::instance();
    registry.forEachImportExtension(nullptr, nullptr);

    size_t count = 0;
    auto& parserFactory = Fio::FileParserFactory::instance();
    std::pair<Fio::FileParserFactory*, size_t*> context(&parserFactory, &count);
    registry.forEachImportExtension(
        [](const char* extension, void* ctx) {
            ASSERT_NE(extension, nullptr);
            EXPECT_GT(std::strlen(extension), 0u);
            auto* context = static_cast<std::pair<Fio::FileParserFactory*, size_t*>*>(ctx);
            const bool imageWithoutCadParser = std::strcmp(extension, "bmp") == 0 || std::strcmp(extension, "png") == 0;
            EXPECT_EQ(context->first->hasParser(context->first->detectFormat(extension)), !imageWithoutCadParser)
                << extension;
            ++*context->second;
        },
        &context);
    EXPECT_GE(count, 16u);
}

TEST(FileIOManagerContractTest, ExtensionLengthExcludesTerminatorAndTruncatesSafely)
{
    Fio::FileIOManager manager;
    char full[2048] = {};
    const size_t importLength = manager.supportedImportExtensions(full, sizeof(full));
    EXPECT_EQ(importLength, std::strlen(full));
    EXPECT_EQ(manager.supportedImportExtensions(nullptr, 0), importLength);

    char exact[2049] = {};
    EXPECT_EQ(manager.supportedImportExtensions(exact, importLength + 1), importLength);
    EXPECT_STREQ(exact, full);

    char one = 'x';
    EXPECT_EQ(manager.supportedImportExtensions(&one, 1), importLength);
    EXPECT_EQ(one, '\0');

    char prefix[5] = { 'x', 'x', 'x', 'x', 'x' };
    EXPECT_EQ(manager.supportedImportExtensions(prefix, 5), importLength);
    EXPECT_EQ(std::strlen(prefix), 4u);
    EXPECT_EQ(std::string(prefix), std::string(full).substr(0, 4));

    char exportFull[512] = {};
    const size_t exportLength = manager.supportedExportExtensions(exportFull, sizeof(exportFull));
    EXPECT_EQ(exportLength, std::strlen(exportFull));
    EXPECT_EQ(manager.supportedExportExtensions(nullptr, 0), exportLength);
    EXPECT_NE(std::string(exportFull).find("dxf"), std::string::npos);
    EXPECT_NE(std::string(exportFull).find("svg"), std::string::npos);
    EXPECT_NE(std::string(exportFull).find("plt"), std::string::npos);
    EXPECT_NE(std::string(exportFull).find("igs"), std::string::npos);
}

TEST(FileIOManagerContractTest, ErrorBufferHandlesNullZeroAndTruncation)
{
    Fio::FileIOManager manager;
    Fio::FioParseResult result{};
    EXPECT_FALSE(manager.importToIR("", Fio::FileFormat::DXF, &result, nullptr, 0));

    char error[8] = { 'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x' };
    EXPECT_FALSE(manager.importToIR("", Fio::FileFormat::DXF, &result, error, sizeof(error)));
    EXPECT_EQ(error[7], '\0');
    EXPECT_LT(std::strlen(error), sizeof(error));
    EXPECT_EQ(std::string(error), "Invalid");

    char exportError[8] = {};
    Fio::FioExportDocument document{};
    EXPECT_FALSE(manager.exportDocument("", Fio::FileFormat::DXF, document, exportError, sizeof(exportError)));
    EXPECT_STREQ(exportError, "Invalid");
}

TEST(FileIOManagerContractTest, ImportCallbacksFireOnSuccessAndFailureWithContext)
{
    const std::string path = writeSvg("apr_manager_callback.svg", false);
    ASSERT_FALSE(path.empty());

    Fio::FileIOManager manager;
    CallbackRecord record;
    manager.setImportCallback(recordImport, &record);

    Fio::FioParseResult result{};
    char error[256] = {};
    ASSERT_TRUE(manager.importToIR(path.c_str(), Fio::FileFormat::SVG, &result, error, sizeof(error))) << error;
    EXPECT_EQ(record.calls, 1);
    EXPECT_TRUE(record.success);
    EXPECT_EQ(record.path, path);

    EXPECT_FALSE(manager.importToIR("", Fio::FileFormat::DXF, &result, error, sizeof(error)));
    EXPECT_EQ(record.calls, 2);
    EXPECT_FALSE(record.success);

    manager.setImportCallback(nullptr, nullptr);
    EXPECT_FALSE(manager.importToIR("", Fio::FileFormat::DXF, &result, error, sizeof(error)));
    EXPECT_EQ(record.calls, 2);

    DxfTest::removeFile(path);
}

TEST(FileIOManagerContractTest, ExportCallbacksFireOnSuccessAndFailureWithContext)
{
    const auto entities = std::vector<Fio::EntityInfo>{
        DxfTest::makeLineEntity(1, 0, 0.0, 0.0, 10.0, 0.0),
    };
    std::vector<uint8_t> blob;
    const Fio::FioExportDocument document = DxfTest::makeExportDoc(entities, {}, blob);
    const std::string path =
        (std::filesystem::temp_directory_path() / "apr_manager_callback.dxf").string();

    Fio::FileIOManager manager;
    CallbackRecord record;
    manager.setExportCallback(recordExport, &record);

    char error[256] = {};
    ASSERT_TRUE(manager.exportDocument(path.c_str(), Fio::FileFormat::DXF, document, error, sizeof(error))) << error;
    EXPECT_EQ(record.calls, 1);
    EXPECT_TRUE(record.success);
    EXPECT_EQ(record.path, path);

    EXPECT_FALSE(manager.exportDocument(path.c_str(), Fio::FileFormat::PDF, document, error, sizeof(error)));
    EXPECT_EQ(record.calls, 2);
    EXPECT_FALSE(record.success);

    manager.setExportCallback(nullptr, nullptr);
    EXPECT_FALSE(manager.exportDocument(path.c_str(), Fio::FileFormat::PDF, document, error, sizeof(error)));
    EXPECT_EQ(record.calls, 2);
    DxfTest::removeFile(path);
}

TEST(FileIOManagerContractTest, SvgFillOptionAndProgressAreForwarded)
{
    const std::string path = writeSvg("apr_manager_option.svg", true);
    ASSERT_FALSE(path.empty());

    Fio::FileIOManager manager;
    EXPECT_TRUE(manager.svgImportFillAsOutline());
    manager.setSvgImportFillAsOutline(false);
    EXPECT_FALSE(manager.svgImportFillAsOutline());

    Fio::FioParseResult result{};
    char error[256] = {};
    ProgressRecord progress;
    EXPECT_FALSE(manager.importToIR(
        path.c_str(), Fio::FileFormat::SVG, &result, error, sizeof(error), recordProgress, &progress));
    EXPECT_EQ(result.entityCount, 0u);
    EXPECT_GT(progress.calls, 0);
    EXPECT_FLOAT_EQ(progress.last, 1.0f);

    manager.setSvgImportFillAsOutline(true);
    ASSERT_TRUE(manager.importToIR(
        path.c_str(), Fio::FileFormat::SVG, &result, error, sizeof(error), recordProgress, &progress))
        << error;
    EXPECT_GT(result.entityCount, 0u);
    EXPECT_GT(progress.calls, 1);
    EXPECT_FLOAT_EQ(progress.last, 1.0f);

    DxfTest::removeFile(path);
}

TEST(FileIOManagerContractTest, NullResultStillParsesAndQueriesRemainUsable)
{
    const std::string path = writeSvg("apr_manager_null_result.svg", false);
    ASSERT_FALSE(path.empty());

    Fio::FileIOManager manager;
    char error[256] = {};
    EXPECT_TRUE(manager.importToIR(path.c_str(), Fio::FileFormat::SVG, nullptr, error, sizeof(error)));
    EXPECT_TRUE(manager.canImport(path.c_str()));
    EXPECT_FALSE(manager.canImport("drawing.unknown"));
    EXPECT_FALSE(manager.canImport(nullptr));
    EXPECT_TRUE(manager.canExport(Fio::FileFormat::DXF));
    EXPECT_TRUE(manager.canExport(Fio::FileFormat::SVG));
    EXPECT_TRUE(manager.canExport(Fio::FileFormat::PLT));
    EXPECT_TRUE(manager.canExport(Fio::FileFormat::UG));
    EXPECT_FALSE(manager.canExport(Fio::FileFormat::PDF));
    EXPECT_FALSE(manager.canExport(Fio::FileFormat::OBJ));
    EXPECT_FALSE(manager.canExport(Fio::FileFormat::Unknown));

    DxfTest::removeFile(path);
}

TEST(FileIOManagerContractTest, ParserExceptionsAreIsolatedAndReported)
{
    auto& parserFactory = Fio::FileParserFactory::instance();
    parserFactory.registerParser(kThrowingParserFormat, createThrowingParser);
    parserFactory.registerParser(kThrowingUnknownParserFormat, createThrowingUnknownParser);

    for (Fio::FileFormat format : { kThrowingParserFormat, kThrowingUnknownParserFormat })
    {
        Fio::FileIOManager manager;
        CallbackRecord callback;
        manager.setImportCallback(recordImport, &callback);
        Fio::FioParseResult result{};
        char error[128] = {};
        EXPECT_FALSE(manager.importToIR("throwing-input", format, &result, error, sizeof(error)));
        EXPECT_STREQ(error, "Exception during IR parse");
        ASSERT_EQ(callback.calls, 1);
        EXPECT_FALSE(callback.success);
    }
}

TEST(FileIOManagerContractTest, WriterWithoutIrInterfaceIsRejected)
{
    auto& writerFactory = Fio::FileWriterFactory::instance();
    writerFactory.registerWriter(kIncompatibleWriterFormat, createMetadataOnlyWriter);
    Fio::FileIOManager manager;
    CallbackRecord callback;
    manager.setExportCallback(recordExport, &callback);

    const std::vector<Fio::EntityInfo> entities = { DxfTest::makeLineEntity(1, 0, 0, 0, 1, 1) };
    const std::vector<Fio::IrLayerInfo> layers;
    std::vector<uint8_t> blob;
    const auto document = DxfTest::makeExportDoc(entities, layers, blob);
    char error[128] = {};
    EXPECT_FALSE(manager.exportDocument("unused.out", kIncompatibleWriterFormat, document, error, sizeof(error)));
    EXPECT_NE(std::string(error).find("does not support IR"), std::string::npos);
    EXPECT_EQ(callback.calls, 1);
    EXPECT_FALSE(callback.success);
}

TEST(FileParserFactoryContractTest, DetectByExtensionAndNullVisitor)
{
    auto& factory = Fio::FileParserFactory::instance();
    EXPECT_EQ(factory.detectFormat("STEP"), Fio::FileFormat::STEP);
    EXPECT_EQ(factory.detectFormat("svgz"), Fio::FileFormat::SVG);
    EXPECT_EQ(factory.detectFormat(".dxf"), Fio::FileFormat::Unknown);
    EXPECT_EQ(factory.detectFormat(nullptr), Fio::FileFormat::Unknown);
    factory.forEachSupportedExtension(nullptr, nullptr);
    factory.destroyParser(nullptr);
}

TEST(FileParserFactoryContractTest, ParserMetadataIsSafeWithSmallBuffers)
{
    auto& factory = Fio::FileParserFactory::instance();
    Fio::IFileParser* svg = factory.createParser(Fio::FileFormat::SVG);
    ASSERT_NE(svg, nullptr);
    EXPECT_GT(svg->formatName(nullptr, 0), 0u);
    char name[32] = {};
    const size_t nameLength = svg->formatName(name, sizeof(name));
    EXPECT_EQ(nameLength, std::strlen(name));
    EXPECT_EQ(svg->lastError(), nullptr);
    svg->setOption("unknown", "value");
    svg->setOption("importFillAsOutline", "not-a-bool");
    EXPECT_EQ(svg->parseToIR(nullptr).entityCount, 0u);
    factory.destroyParser(svg);

    Fio::IFileParser* pdf = factory.createParser(Fio::FileFormat::PDF);
    ASSERT_NE(pdf, nullptr);
    EXPECT_EQ(pdf->parseToIR("").entityCount, 0u);
    factory.destroyParser(pdf);
}

TEST(FileWriterFactoryContractTest, DefaultWritersAndMetadataMatchRegistrations)
{
    auto& factory = Fio::FileWriterFactory::instance();
    factory.initDefaults();
    factory.initDefaults();

    const Fio::FileFormat formats[] = { Fio::FileFormat::DXF, Fio::FileFormat::SVG, Fio::FileFormat::PLT,
        Fio::FileFormat::UG,
#if FILEIO_NATIVE
        Fio::FileFormat::Native, Fio::FileFormat::Native3D,
#endif
    };
    for (Fio::FileFormat format : formats)
    {
        ASSERT_TRUE(factory.hasWriter(format));
        Fio::IFileWriter* writer = factory.createWriter(format);
        ASSERT_NE(writer, nullptr);
        EXPECT_EQ(writer->format(), format);
        EXPECT_GT(writer->formatName(nullptr, 0), 0u);
        EXPECT_GT(writer->defaultExtension(nullptr, 0), 0u);
        factory.destroyWriter(writer);
    }

    EXPECT_EQ(factory.createWriter(Fio::FileFormat::Unknown), nullptr);
    factory.destroyWriter(nullptr);
    factory.forEachSupportedExtension(nullptr, nullptr);

    size_t count = 0;
    factory.forEachSupportedExtension(
        [](const char* extension, void* ctx) {
            ASSERT_NE(extension, nullptr);
            EXPECT_GT(std::strlen(extension), 0u);
            ++*static_cast<size_t*>(ctx);
        },
        &count);
    EXPECT_EQ(count, sizeof(formats) / sizeof(formats[0]));
}

TEST(WriterMetadataTest, IrWritersReportStableNamesAndExtensions)
{
    expectWriterMetadata<Fio::DxfFileWriter>(Fio::FileFormat::DXF, "AutoCAD DXF", "dxf");
    expectWriterMetadata<Fio::SvgWriter>(Fio::FileFormat::SVG, "SVG", "svg");
    expectWriterMetadata<Fio::PltWriter>(Fio::FileFormat::PLT, "HPGL PLT", "plt");
    expectWriterMetadata<Fio::UgWriter>(Fio::FileFormat::UG, "IGES 5.3 (UG/NX)", "igs");
}
