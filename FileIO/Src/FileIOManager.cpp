#include "FileIO/FileIOManager.h"
#include "FileIO/FileParserFactory.h"
#include "FileIO/FileWriterFactory.h"
#include "FileIO/FormatRegistry.h"
#include "FileIO/IFileParser.h"
#include "FileIO/IFileWriter.h"
#include "FileIO/IFileExportWriter.h"
#include "Log/AprLogger.h"

#include <cstring>
#include <exception>
#include <string>
#include <vector>
#include <memory>

namespace Fio
{
    namespace
    {
        void writeError(char* buffer, size_t bufferSize, const std::string& message)
        {
            if (!buffer || bufferSize == 0)
            {
                return;
            }
            size_t n = message.size();
            if (n >= bufferSize)
            {
                n = bufferSize - 1;
            }
            std::memcpy(buffer, message.data(), n);
            buffer[n] = '\0';
        }

        size_t writeExtensions(const std::vector<std::string>& exts, char* buffer, size_t bufferSize)
        {
            std::string joined;
            for (size_t i = 0; i < exts.size(); ++i)
            {
                if (i > 0)
                {
                    joined += ' ';
                }
                joined += exts[i];
            }
            size_t needed = joined.size() + 1;  // 含结尾 '\0'
            if (buffer && bufferSize > 0)
            {
                size_t n = joined.size();
                if (n >= bufferSize)
                {
                    n = bufferSize - 1;
                }
                std::memcpy(buffer, joined.data(), n);
                buffer[n] = '\0';
            }
            return needed;
        }
    }  // namespace

    FileIOManager::FileIOManager()
    {
        // 解析器通过各 .cpp 末尾的静态初始化器自注册，无需显式 initDefaults()
        FileWriterFactory::instance().initDefaults();
    }

    FileIOManager::~FileIOManager() = default;

    void FileIOManager::setImportCallback(ImportCallback callback, void* ctx)
    {
        m_importCallback = callback;
        m_importCtx = ctx;
    }

    void FileIOManager::setExportCallback(ExportCallback callback, void* ctx)
    {
        m_exportCallback = callback;
        m_exportCtx = ctx;
    }

    bool FileIOManager::importToIR(const char* filePath,
        FileFormat format,
        FioParseResult* outResult,
        char* errorBuffer,
        size_t errorBufferSize,
        ParseProgressCallback onProgress,
        void* progressCtx)
    {
        if (outResult)
        {
            *outResult = FioParseResult{};
        }

        // 文件路径空指针检查
        if (!filePath || filePath[0] == '\0')
        {
            APR_ERROR("[FileIO] importToIR: invalid file path (null or empty)");
            writeError(errorBuffer, errorBufferSize, "Invalid file path: path is null or empty");
            if (m_importCallback)
            {
                m_importCallback(filePath ? filePath : "(null)", false, m_importCtx);
            }
            return false;
        }

        auto& factory = FileParserFactory::instance();
        if (!factory.hasParser(format))
        {
            if (m_importCallback)
            {
                m_importCallback(filePath, false, m_importCtx);
            }
            APR_ERRORF("[FileIO] importToIR: no parser registered for format=%d", static_cast<int>(format));
            writeError(errorBuffer, errorBufferSize, "No parser registered for this format");
            return false;
        }

        IFileParser* parser = factory.createParser(format);
        if (!parser)
        {
            if (m_importCallback)
            {
                m_importCallback(filePath, false, m_importCtx);
            }
            APR_ERRORF("[FileIO] importToIR: parser creation failed for format=%d", static_cast<int>(format));
            writeError(errorBuffer, errorBufferSize, "Failed to create parser");
            return false;
        }

        // SVG 导入开关：是否把纯填充色块也导入为轮廓线
        // 通过 setOption 统一下发，解析器按需覆写处理，无需 Facade 知道具体类型
        parser->setOption("importFillAsOutline", m_svgImportFillAsOutline ? "true" : "false");

        FioParseResult result;
        try
        {
            result = parser->parseToIRWithProgress(filePath, onProgress, progressCtx);
        }
        catch (const std::exception& e)
        {
            // 异常类型与文案必须落日志：errorBuffer 只回一句概括，排查时不够用
            APR_CRITICALF(
                "[FileIO] importToIR: exception from parser (format=%d): %s", static_cast<int>(format), e.what());
            factory.destroyParser(parser);
            if (m_importCallback)
            {
                m_importCallback(filePath, false, m_importCtx);
            }
            writeError(errorBuffer, errorBufferSize, "Exception during IR parse");
            return false;
        }
        catch (...)
        {
            APR_CRITICALF("[FileIO] importToIR: unknown exception from parser (format=%d)", static_cast<int>(format));
            factory.destroyParser(parser);
            if (m_importCallback)
            {
                m_importCallback(filePath, false, m_importCtx);
            }
            writeError(errorBuffer, errorBufferSize, "Exception during IR parse");
            return false;
        }
        // 解析器说得清失败原因时（如 DXF 版本/代码页不匹配）把原因带给调用方，
        // 而不是统一报「没有图元」。必须在 destroyParser 之前取。
        std::string parserError;
        if (const char* detail = parser->lastError(); detail != nullptr && detail[0] != '\0')
        {
            parserError = detail;
        }
        factory.destroyParser(parser);

        // parseToIR 返回空结果（entityCount == 0）视为解析失败。
        if (result.entityCount == 0)
        {
            if (m_importCallback)
            {
                m_importCallback(filePath, false, m_importCtx);
            }
            APR_WARNF("[FileIO] importToIR: parser produced no entity (format=%d, layers=%u, groups=%u, warnings=%u)",
                static_cast<int>(format),
                result.layerCount,
                result.groupCount,
                result.warningCount);
            writeError(errorBuffer,
                errorBufferSize,
                parserError.empty() ? std::string("IR parse produced no entities") : parserError);
            return false;
        }

        if (m_importCallback)
        {
            m_importCallback(filePath, true, m_importCtx);
        }

        if (outResult)
        {
            *outResult = result;
        }

        return true;
    }

    bool FileIOManager::exportDocument(const char* filePath,
        FileFormat format,
        const FioExportDocument& document,
        char* errorBuffer,
        size_t errorBufferSize)
    {
        if (!filePath || filePath[0] == '\0')
        {
            APR_ERROR("[FileIO] exportDocument: invalid file path (null or empty)");
            writeError(errorBuffer, errorBufferSize, "Invalid file path: path is null or empty");
            if (m_exportCallback)
            {
                m_exportCallback(filePath ? filePath : "(null)", false, m_exportCtx);
            }
            return false;
        }

        auto& factory = FileWriterFactory::instance();
        if (!factory.hasWriter(format))
        {
            if (m_exportCallback)
            {
                m_exportCallback(filePath, false, m_exportCtx);
            }
            writeError(errorBuffer, errorBufferSize, "No writer registered for this format");
            return false;
        }

        IFileWriter* writer = factory.createWriter(format);
        if (!writer)
        {
            if (m_exportCallback)
            {
                m_exportCallback(filePath, false, m_exportCtx);
            }
            writeError(errorBuffer, errorBufferSize, "Failed to create writer");
            return false;
        }

        auto* irWriter = dynamic_cast<IFileExportWriter*>(writer);
        if (!irWriter)
        {
            factory.destroyWriter(writer);
            if (m_exportCallback)
            {
                m_exportCallback(filePath, false, m_exportCtx);
            }
            writeError(errorBuffer, errorBufferSize, "Writer does not support IR export interface");
            return false;
        }

        const bool ok = irWriter->writeDocument(filePath, document, errorBuffer, errorBufferSize);
        factory.destroyWriter(writer);

        if (m_exportCallback)
        {
            m_exportCallback(filePath, ok, m_exportCtx);
        }
        return ok;
    }

    FileFormat FileIOManager::detectFormat(const char* filePath) const
    {
        return FormatRegistry::instance().detectFormat(filePath);
    }

    size_t FileIOManager::supportedImportExtensions(char* buffer, size_t bufferSize) const
    {
        std::vector<std::string> exts;
        FileParserFactory::instance().forEachSupportedExtension(
            [](const char* ext, void* ctx) {
                static_cast<std::vector<std::string>*>(ctx)->emplace_back(ext);
            },
            &exts);
        return writeExtensions(exts, buffer, bufferSize);
    }

    size_t FileIOManager::supportedExportExtensions(char* buffer, size_t bufferSize) const
    {
        std::vector<std::string> exts;
        FileWriterFactory::instance().forEachSupportedExtension(
            [](const char* ext, void* ctx) {
                static_cast<std::vector<std::string>*>(ctx)->emplace_back(ext);
            },
            &exts);
        return writeExtensions(exts, buffer, bufferSize);
    }

    bool FileIOManager::canImport(const char* filePath) const
    {
        FileFormat fmt = detectFormat(filePath);
        return fmt != FileFormat::Unknown && FileParserFactory::instance().hasParser(fmt);
    }

    bool FileIOManager::canExport(FileFormat format) const
    {
        return FileWriterFactory::instance().hasWriter(format);
    }
}  // namespace Fio