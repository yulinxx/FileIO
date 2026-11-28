#pragma once

#include "FileIO/FileIOAPI.h"
#include "FileIO/FileFormat.h"
#include "FileIO/FioTypes.h"

#include <memory>
#include <vector>

namespace Eg
{
    struct AprEntity;
}

namespace Fio
{
    // 兼容别名：Main 侧 IImportReader / IExportWriter 等仍使用 Fio::VecAprEntityPtr。
    // 仅为类型别名（using），无 ABI 影响。导入只有 parseToIR 一条链路（旧 ILegacyParser::parse
    // 已删除）；导出仍经 ILegacyWriter::write（见 ILegacyTypes.h）。
    using VecAprEntityPtr = std::vector<std::unique_ptr<Eg::AprEntity>>;

    class FILEIO_API IFileParser
    {
    public:
        // 析构定义移至 .cpp 避免 STL 跨 DLL 边界
        virtual ~IFileParser();

        virtual FileFormat format() const = 0;

        /// 遍历支持的扩展名（回调模式替代 std::vector<std::string> 返回）
        virtual void forEachSupportedExtension(void (*visitor)(const char*, void*), void* ctx) const = 0;

        /// 格式名称（buffer 模式替代 std::string 返回）
        virtual size_t formatName(char* buffer, size_t bufferSize) const = 0;

        // ---- 新版 API（推荐） ----
        // 输出中立 IR（FioParseResult），纯 POD 类型，跨 DLL 安全
        // 调用方通过 FioEntityConverter 将 IR 转换为 Engine 领域对象
        virtual FioParseResult parseToIR(const char* filePath);

        /// 带进度上报的 IR 解析（可选覆写）。
        ///
        /// 默认实现忽略进度回调、直接转调 parseToIR()，因此尚未接入进度的解析器
        /// 无需改动。支持进度的解析器（PLT / DXF / SVG）覆写本方法，在长循环里按
        /// [0,1] 调用 onProgress（onProgress 可能为空，需判空）。
        virtual FioParseResult parseToIRWithProgress(
            const char* filePath, ParseProgressCallback onProgress, void* progressCtx);

        /// 解析器选项设置（key-value 字符串对）。
        ///
        /// 默认实现为空操作（no-op），解析器按需覆写处理各自支持的选项。
        /// Facade 在创建解析器后、调用 parseToIR 之前统一调用此方法，
        /// 避免对具体解析器类型做 dynamic_cast。
        ///
        /// 已知选项：
        ///   "importFillAsOutline" — "true"/"false"，是否把纯填充色块导入为轮廓线
        virtual void setOption(const char* /*key*/, const char* /*value*/) {}

        /// 最近一次 parseToIR 的失败原因（UTF-8，可选覆写）。
        ///
        /// FioParseResult 是冻结的 POD，装不下错误文本；解析器能说清原因时（如 DXF 版本/代码页
        /// 不匹配）经此透出，FileIOManager::importToIR 把它写进 errorBuffer。
        /// 返回 nullptr 或空串表示没有更具体的原因。
        virtual const char* lastError() const
        {
            return nullptr;
        }
    };
}  // namespace Fio
