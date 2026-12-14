#pragma once

// ---- IFileExportWriter：外部格式导出的中立 IR 接口 ----
//
// 与 IFileWriter（格式元信息）分开：写出器只实现自己支持的接口。
// 原生格式（NativeWriter）仍走 Src/Internal/ILegacyWriter 的 Engine 图元路径，
// 不实现本接口。
//
// 参数与返回值都是 ABI 安全形态：
//   - filePath 为 UTF-8 const char*；
//   - document 为纯 POD 借用视图（所有权见 FioExportTypes.h）；
//   - 错误消息写入调用方缓冲区，返回 bool。
// ----

#include "FileIO/FileIOAPI.h"

#include "Engine/FioContract/FioExportTypes.h"

#include <cstddef>

namespace Fio
{
    class FILEIO_API IFileExportWriter
    {
    public:
        virtual ~IFileExportWriter();

        virtual bool writeDocument(const char* filePath,
            const FioExportDocument& document,
            char* errorBuffer,
            size_t errorBufferSize) = 0;
    };
}  // namespace Fio
