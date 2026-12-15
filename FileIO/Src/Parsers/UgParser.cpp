/**
 * @file UgParser.cpp
 * @brief UG/NX 格式解析器实现
 */
#include "FileIO/Parsers/UgParser.h"
#include "IrProjector.h"

#include "Log/AprLogger.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    // IGES 行号：固定宽度格式下，行号位于每行末尾 8 列。
    // 段标记（S/G/D/P/T）位于第 73 列（1-based）。
    constexpr std::size_t kIgesSectionCol = 72;
    // 常用 IGES 图元类型号
    constexpr int kEntityCircularArc = 100;
    constexpr int kEntityCopiousData = 106;
    constexpr int kEntityLine = 110;
    constexpr int kEntityPoint = 116;

    struct IgesEntity
    {
        int type = 0;
        int paramLineStart = 0;  // 参数数据区起始行号（1-based）
    };

    // 解析固定 8 列字段中的数值
    double parseField(const std::string& field)
    {
        if (field.empty())
        {
            return 0.0;
        }
        try
        {
            std::string trimmed = field;
            while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front())))
            {
                trimmed.erase(trimmed.begin());
            }
            while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back())))
            {
                trimmed.pop_back();
            }
            return std::stod(trimmed);
        }
        catch (...)
        {
            return 0.0;
        }
    }

    // 逐 token 解析 IGES 参数数据行（逗号分隔，分号结束），跳过参数名首 token
    std::vector<double> parseParamTokens(const std::string& line)
    {
        std::vector<double> tokens;
        std::string token;
        bool first = true;  // 参数行第一个字段是参数名（如 "110," 或 "100,0,0" 的图元引用），忽略

        std::istringstream stream(line);
        while (std::getline(stream, token, ','))
        {
            // 去掉行尾分号
            if (!token.empty() && token.back() == ';')
            {
                token.pop_back();
            }
            if (first)
            {
                first = false;
                continue;
            }
            tokens.push_back(parseField(token));
        }
        return tokens;
    }
}  // namespace

namespace Fio
{
    FioParseResult UgParser::parseToIR(const char* filePath)
    {
        APR_INFOF("[UgParser] parseToIR START: filePath=%s", filePath ? filePath : "");

        // 统一缓冲区管理（与 DxfParser/StlParser 一致）
        IrPublisher& pub = IrPublisher::threadLocal();
        pub.reset();

        std::vector<std::string> warnings;  // 本地警告，publish 时合入 pub

        if (!filePath)
        {
            APR_ERROR("[UgParser] parseToIR: null filePath");
            return FioParseResult{};
        }

        // ---- 1. 读取文件到内存 ----
        // 使用 u8path 处理 Windows 下中文/空格路径，兼容 UTF-8 编码的文件路径。
        std::ifstream file(std::filesystem::u8path(filePath), std::ios::binary);
        if (!file.is_open())
        {
            APR_ERRORF("[UgParser] parseToIR: Cannot open file: %s", filePath);
            return FioParseResult{};
        }
        std::vector<std::string> lines;
        std::string line;
        while (std::getline(file, line))
        {
            // 去除行尾回车（Windows CRLF）
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }
            lines.push_back(line);
        }

        // ---- 2. 收集目录段 (D) 的图元类型与参数起始行 ----
        // IGES 目录段每个图元占 2 行：第一行含图元类型(1-8列)与指针信息，
        // 第二行含参数数据起始行号(41-48列)。两行均以 'D' 为段字母(index 72)。
        std::vector<IgesEntity> entities;
        std::vector<std::pair<std::string, std::string>> directoryRows;  // 收集 D 段行（按出现顺序）
        {
            bool inDirectory = false;
            for (std::size_t i = 0; i < lines.size(); ++i)
            {
                const std::string& l = lines[i];
                if (l.size() < kIgesSectionCol)
                {
                    continue;
                }
                const char section = l[kIgesSectionCol];
                if (section == 'S' || section == 'G')
                {
                    inDirectory = false;
                    continue;
                }
                if (section == 'D')
                {
                    inDirectory = true;
                }
                else if (section == 'P' || section == 'T')
                {
                    inDirectory = false;  // 目录段结束
                }
                if (inDirectory)
                {
                    // 每行记录两类信息：图元类型(1-8列) 与 参数数据指针(9-16列)
                    directoryRows.emplace_back(l.substr(0, 8), l.substr(8, 8));
                }
            }
        }

        // 每 2 行构成一个图元目录条目：第一行的类型与参数指针即可（第二行多为颜色/权重等外观属性）
        for (std::size_t i = 0; i + 1 < directoryRows.size(); i += 2)
        {
            IgesEntity ent;
            ent.type = static_cast<int>(parseField(directoryRows[i].first));  // 第一行 1-8 列：图元类型
            ent.paramLineStart =
                static_cast<int>(parseField(directoryRows[i].second));  // 第一行 9-16 列：参数数据指针(行号)
            if (ent.type > 0)
            {
                entities.push_back(ent);
            }
        }

        // ---- 3. 预建「参数行号 → 参数文本」映射（参数段 P） ----
        // 只保留前 72 列数据区：第 73 列是段字母 'P'，74-80 列是行号，
        // 它们不是参数内容，若原样参与分词会在末个参数后拼出垃圾字符。
        std::vector<std::string> paramLines;  // index = 行号 - 1
        bool inParam = false;
        for (const std::string& l : lines)
        {
            if (l.size() < kIgesSectionCol)
            {
                continue;
            }
            const char section = l[kIgesSectionCol];
            if (section == 'P')
            {
                inParam = true;
            }
            else if (section == 'T')
            {
                inParam = false;
                break;
            }
            if (inParam)
            {
                paramLines.push_back(l.substr(0, kIgesSectionCol));
            }
        }

        // ---- 4. 解析各图元为 IR ----
        for (const IgesEntity& ent : entities)
        {
            const int paramLine = ent.paramLineStart;
            if (paramLine <= 0 || paramLine > static_cast<int>(paramLines.size()))
            {
                warnings.emplace_back("IGES entity has invalid param line: type=" + std::to_string(ent.type));
                continue;
            }

            // 一个图元的参数可能跨多行 P 记录（每行只有 72 列），直到分号结束。
            // 只取首行会把折线（106）等长参数记录截断成半截数据，所以这里按行拼接，
            // 遇到 ';' 立即停止，避免把后续图元的参数一起吞进来。
            std::string paramText = paramLines[static_cast<size_t>(paramLine - 1)];
            if (paramText.find(';') == std::string::npos)
            {
                for (int line = paramLine + 1; line <= static_cast<int>(paramLines.size()); ++line)
                {
                    paramText += paramLines[static_cast<size_t>(line - 1)];
                    if (paramText.find(';') != std::string::npos)
                    {
                        break;
                    }
                }
            }
            const size_t semi = paramText.find(';');
            if (semi != std::string::npos)
            {
                paramText.resize(semi);
            }

            const std::vector<double> p = parseParamTokens(paramText);

            EntityInfo info;
            info.type = EntityType::Unknown;
            info.sourceId = static_cast<uint64_t>(pub.entities().size()) + 1;

            switch (ent.type)
            {
            case kEntityLine:
            {
                // 标准 IGES 110：X1,Y1,Z1,X2,Y2,Z2。
                // 部分历史实现会在最前面额外写 ZT；对 7 个及以上参数保留兼容读取。
                if (p.size() >= 7)
                {
                    info.type = EntityType::Line;
                    info.line.x1 = p[1];
                    info.line.y1 = p[2];
                    info.line.x2 = p[4];
                    info.line.y2 = p[5];
                }
                else if (p.size() >= 6)
                {
                    info.type = EntityType::Line;
                    info.line.x1 = p[0];
                    info.line.y1 = p[1];
                    info.line.x2 = p[3];
                    info.line.y2 = p[4];
                }
                break;
            }
            case kEntityCircularArc:
            {
                // 100 圆弧参数（IGES 5.3）：ZT(1) XC(2) YC(3) X1(4) Y1(5) X2(6) Y2(7)
                // (XC,YC) 为圆心，(X1,Y1) 为起点，(X2,Y2) 为终点；起止点重合表示整圆。
                if (p.size() < 7)
                {
                    warnings.emplace_back("IGES arc has too few parameters");
                    break;
                }
                const double cx = p[1];
                const double cy = p[2];
                const double x1 = p[3];
                const double y1 = p[4];
                const double x2 = p[5];
                const double y2 = p[6];
                const double r = std::sqrt((x1 - cx) * (x1 - cx) + (y1 - cy) * (y1 - cy));

                info.type = EntityType::Arc;
                info.arc.cx = cx;
                info.arc.cy = cy;
                info.arc.r = r;
                info.arc.sa = std::atan2(y1 - cy, x1 - cx);
                info.arc.ea = std::atan2(y2 - cy, x2 - cx);

                // 起止点重合 = 整圆，Arc 的 sa==ea 在 IR 里会被当成零扫掠，必须降级成 Circle。
                const double gap = std::sqrt((x2 - x1) * (x2 - x1) + (y2 - y1) * (y2 - y1));
                if (gap < 1e-9 * std::max(1.0, r))
                {
                    info.type = EntityType::Circle;
                    info.circle.cx = cx;
                    info.circle.cy = cy;
                    info.circle.r = r;
                }
                break;
            }
            case kEntityPoint:
            {
                // 116 点参数：Z(1) X(2) Y(3) Z(4)
                if (p.size() < 3)
                {
                    break;
                }
                info.type = EntityType::Point;
                info.line.x1 = p[1];  // 复用 line 字段承载坐标
                info.line.y1 = p[2];
                info.line.x2 = p[1];
                info.line.y2 = p[2];
                break;
            }
            case kEntityCopiousData:
            {
                // 106 折线（点序列）：IP(1) N(2) 坐标(3...)
                // IP=1 为二维点对 (x,y)，IP>=2 为三维点 (x,y,z)，下游只取 X/Y。
                // 此前按「跳过 3 个 token、固定点对」解析会整体错位，且忽略 N 把控制点也连进轮廓。
                if (p.size() < 4)
                {
                    break;
                }
                const int ip = static_cast<int>(p[0]);
                const std::size_t stride = (ip >= 2) ? 3u : 2u;
                if (p.size() < 2 + stride * 2)
                {
                    break;
                }

                std::size_t pointCount = (p.size() - 2) / stride;
                // N 是权威点数；它与实际 token 数不一致时取较小值，避免越界读。
                const long long declared = static_cast<long long>(p[1]);
                if (declared > 0 && static_cast<std::size_t>(declared) < pointCount)
                {
                    pointCount = static_cast<std::size_t>(declared);
                }
                if (pointCount < 2)
                {
                    break;
                }

                std::vector<double> pts;
                pts.reserve(pointCount * 2);
                for (std::size_t i = 0; i < pointCount; ++i)
                {
                    pts.push_back(p[2 + i * stride]);
                    pts.push_back(p[3 + i * stride]);
                }
                info.type = EntityType::Polyline;
                info.vertexCount = static_cast<uint32_t>(pts.size() / 2);
                // 顶点序列存入扩展数据块
                const std::size_t offset = pub.blob().size();
                const std::size_t bytes = pts.size() * sizeof(double);
                pub.blob().resize(offset + bytes);
                std::memcpy(pub.blob().data() + offset, pts.data(), bytes);
                info.extensionDataOffset = static_cast<uint32_t>(offset);
                info.extensionDataSize = static_cast<uint32_t>(bytes);
                break;
            }
            default:
                // 其他类型（124 变换矩阵、102 复合曲线等）暂不支持，跳过并提示
                warnings.emplace_back("Unsupported IGES entity type: " + std::to_string(ent.type));
                break;
            }

            if (info.type != EntityType::Unknown)
            {
                pub.entities().push_back(info);
            }
        }

        // 合入本地警告到 pub
        for (auto& w : warnings)
        {
            pub.warnings().push_back(std::move(w));
        }

        if (pub.entities().empty())
        {
            APR_WARNF("[UgParser] parseToIR: no supported entities in IGES file: %s", filePath);
            return FioParseResult{};
        }

        APR_INFOF("[UgParser] parseToIR END: %u entities, %u warnings: %s",
            static_cast<uint32_t>(pub.entities().size()),
            static_cast<uint32_t>(pub.warnings().size()),
            filePath);
        return pub.publish("UG/IGES");
    }
}  // namespace Fio

#include "FileIO/FileParserFactory.h"

namespace Fio
{
    namespace
    {
        static struct UgRegistrar
        {
            UgRegistrar()
            {
                FileParserFactory::instance().registerParser(FileFormat::UG, []() -> IFileParser* {
                    return new UgParser();
                });
            }
        } s_ugRegistrar;
    }  // namespace
}  // namespace Fio