#pragma once

#include "FileIO/IFileParser.h"

#include <string>

namespace Fio
{
    // 加导出宏的原因：测试与外部工具会直接构造 DxfParser 调用 parseToIR，
    // 不加则链接期报 LNK2001/LNK2019。与 StlParser / UgParser / NativeParser 口径一致。
    class FILEIO_API DxfParser : public IFileParser
    {
    public:
        DxfParser() = default;
        ~DxfParser() override = default;

    public:
        FileFormat format() const override;
        size_t formatName(char* buffer, size_t bufferSize) const override;
        void forEachSupportedExtension(void (*visitor)(const char*, void*), void* ctx) const override;

        // 输出中立 IR（跨 DLL 安全）。DXF 只有这一条导入链路，旧 parse() 已删除。
        FioParseResult parseToIR(const char* filePath) override;

        // 带进度：libdxfrw 不透出文件位置，按已产出图元数做单调估算上报
        FioParseResult parseToIRWithProgress(
            const char* filePath, ParseProgressCallback onProgress, void* progressCtx) override;

        /// 最近一次 parseToIR 的失败原因（含 libdxfrw 结构化诊断、$ACADVER、代码页）；成功时为空串
        const char* lastError() const override;

    private:
        FioParseResult parseToIRImpl(const char* filePath, ParseProgressCallback onProgress, void* progressCtx);
        void setLastError(const std::string& message);

        // 定长缓冲而非 std::string：导出类不带 STL 数据成员，避免跨 DLL 布局问题（C4251）
        char m_lastError[1024] = {};
    };
}  // namespace Fio