#pragma once

// Legacy 解析/写入类型定义
//
// 导入侧的 ILegacyParser::parse 与 DXF 专用的 DxfLayerInfo / 图层映射字段已随旧导入链路删除
// （导入只走 parseToIR → FioParseResult）。这里只剩：
//   - ParseResult：NativeParser::parseDocument 的返回值（原生格式不走 IR）；
//   - WriteResult / ILegacyWriter：导出链路仍在使用。
// 二者携带 STL 类型，跨越 DLL 边界不安全，因此只在 FileIO.dll 内部及同编译配置的测试中消费。
// VecAprEntityPtr 别名仍由公开头 IFileParser.h 提供（Main 侧使用），此处直接复用。
//
// 本头文件为公共头（Include/FileIO/），供导出类（DxfParser、NativeWriter 等）
// 的头文件 include，避免 Src/Internal 路径从公共头泄漏。

#include "FileIO/IFileParser.h"

#include <memory>
#include <string>
#include <vector>

namespace Eg
{
    struct AprEntity;
}

namespace Fio
{
    /// Legacy 解析结果结构体（仅 DLL 内部使用）
    struct ParseResult
    {
        bool success = false;
        std::string errorMessage;
        std::vector<std::string> warnings;

        static ParseResult ok()
        {
            return { true, {}, {} };
        }

        static ParseResult ok(const std::vector<std::string>& warns)
        {
            return { true, {}, warns };
        }

        static ParseResult fail(const std::string& msg)
        {
            return { false, msg, {} };
        }

        static ParseResult fail(const std::string& msg, const std::vector<std::string>& warns)
        {
            return { false, msg, warns };
        }
    };

    /// Legacy 写入结果结构体（仅 DLL 内部使用）
    struct WriteResult
    {
        bool success = false;
        std::string errorMessage;

        static WriteResult ok()
        {
            return { true, {} };
        }

        static WriteResult fail(const std::string& msg)
        {
            return { false, msg };
        }
    };

    /// Legacy 写入接口（仅 DLL 内部使用）
    class ILegacyWriter
    {
    public:
        virtual ~ILegacyWriter() = default;
        virtual WriteResult write(const char* filePath, const VecAprEntityPtr& entities) = 0;
    };
}  // namespace Fio
