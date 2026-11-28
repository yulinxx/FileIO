#pragma once

#include "FileIO/FileIOAPI.h"
#include "FileIO/FileFormat.h"
#include "FileIO/FioTypes.h"

#include <cstddef>

namespace Eg
{
    struct AprEntity;
}

namespace Fio
{
    /**
     * @brief 统一导入/导出管理器（外观模式）
     *
     * ABI 安全接口：
     * - 字符串统一使用 const char*（UTF-8）
     * - 导入只输出中立 IR（importToIR → FioParseResult，POD），FileIO 不再实例化 Engine 图元；
     *   旧的 importFile()（直接产出 Eg::AprEntity 数组）已删除
     * - 导出图元使用裸指针数组 + 计数（Eg::AprEntity* const*），借用不转移所有权
     * - 错误消息写入调用方缓冲区
     * - 回调均为 C 函数指针 + void* ctx（不使用 std::function）
     */
    class FILEIO_API FileIOManager
    {
    public:
        using ImportCallback = void (*)(const char* filePath, bool success, void* ctx);
        using ExportCallback = void (*)(const char* filePath, bool success, void* ctx);

        explicit FileIOManager();
        ~FileIOManager();

        FileIOManager(const FileIOManager&) = delete;
        FileIOManager& operator=(const FileIOManager&) = delete;

        void setImportCallback(ImportCallback callback, void* ctx = nullptr);
        void setExportCallback(ExportCallback callback, void* ctx = nullptr);

        /// SVG 导入开关：是否把纯填充(fill-only)色块也导入为闭合轮廓线。
        /// 默认 false = 只保留描边线条（跳过纯填充色块）。
        void setSvgImportFillAsOutline(bool enable)
        {
            m_svgImportFillAsOutline = enable;
        }

        bool svgImportFillAsOutline() const
        {
            return m_svgImportFillAsOutline;
        }

        // ---- IR 导入（中立 POD 路径） ----
        // 输出中立 IR（FioParseResult），不实例化 Engine 对象。
        // 调用方通过 FioEntityConverter（Main 层）将 IR 转换为领域对象。
        //
        // 注意：FioParseResult 内的指针指向解析器内部缓冲区，仅在本函数返回后
        // 到下一次同线程解析调用前有效，调用方需立即消费（如立即转换）。
        // 若解析失败返回 false，错误消息写入 errorBuffer（解析器给得出具体原因时用它，见 IFileParser::lastError）。
        // onProgress 非空时，解析器在长循环里按 [0,1] 上报进度；在调用线程同步回调。
        bool importToIR(const char* filePath,
            FileFormat format,
            FioParseResult* outResult,
            char* errorBuffer,
            size_t errorBufferSize,
            ParseProgressCallback onProgress = nullptr,
            void* progressCtx = nullptr);

        // ---- 导出 ----
        // 图元以裸指针数组传入（借用，不转移所有权）。
        bool exportFile(const char* filePath,
            FileFormat format,
            const Eg::AprEntity* const* entities,
            size_t entityCount,
            char* errorBuffer,
            size_t errorBufferSize);

        bool exportFile(const char* filePath,
            const Eg::AprEntity* const* entities,
            size_t entityCount,
            char* errorBuffer,
            size_t errorBufferSize);

        // ---- 查询 ----
        FileFormat detectFormat(const char* filePath) const;

        // 扩展名列表写入 buffer（空格分隔），返回所需长度（不含结尾 '\0'）
        size_t supportedImportExtensions(char* buffer, size_t bufferSize) const;
        size_t supportedExportExtensions(char* buffer, size_t bufferSize) const;

        bool canImport(const char* filePath) const;
        bool canExport(FileFormat format) const;

    private:
        ImportCallback m_importCallback = nullptr;
        void* m_importCtx = nullptr;
        ExportCallback m_exportCallback = nullptr;
        void* m_exportCtx = nullptr;
        bool m_svgImportFillAsOutline = true;
    };
}  // namespace Fio
