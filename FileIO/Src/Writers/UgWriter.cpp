#include "FileIO/Writers/UgWriter.h"

#include "IrBlobReader.h"
#include "IrGeometrySampling.h"
#include "IrNurbsEval.h"

#include "Log/AprLogger.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>
#include <vector>

namespace Fio
{
    namespace
    {
        void ugWriteError(char* buffer, size_t size, const std::string& message)
        {
            if (buffer == nullptr || size == 0)
            {
                return;
            }
            std::strncpy(buffer, message.c_str(), size - 1);
            buffer[size - 1] = '\0';
        }

        // 格式化双精度为 IGES 参数字符串
        std::string igesDouble(double v)
        {
            std::ostringstream oss;
            oss.imbue(std::locale::classic());  // IGES 参数小数点必须是 '.'，不随系统 locale 变化
            oss << std::fixed << std::setprecision(6) << v;
            std::string s = oss.str();
            // 去除尾部多余的零
            const auto dot = s.find('.');
            if (dot != std::string::npos)
            {
                const auto last = s.find_last_not_of('0');
                if (last == dot)
                {
                    s.erase(dot);
                }
                else
                {
                    s.erase(last + 1);
                }
            }
            if (s.empty())
            {
                s = "0";
            }
            return s;
        }

        // 写固定 80 列记录：1-72 列为数据，73 列为段字母，74-80 列为序号。
        void writeSectionRecord(std::ostream& out, const std::string& data, char section, int sequence)
        {
            std::string record = data;
            if (record.size() < 72)
            {
                record.append(72 - record.size(), ' ');
            }
            record += section;
            std::ostringstream tail;
            tail << std::setw(7) << sequence;
            record += tail.str();
            out << record << '\n';
        }

        // 写目录段条目 (D) - 每个图元占2行 (共160字符)
        void writeDirectoryEntry(
            std::ostream& out, int& dirSeq, int entityType, int paramPointer, int paramCount, int color = 256)
        {
            std::ostringstream de1;
            de1 << std::setw(8) << entityType    // 1-8:   图元类型号
                << std::setw(8) << paramPointer  // 9-16:  参数数据指针
                << std::setw(8) << 0             // 17-24: 结构
                << std::setw(8) << 1             // 25-32: 线型 (1=Solid)
                << std::setw(8) << 0             // 33-40: 图层
                << std::setw(8) << 0             // 41-48: 视图
                << std::setw(8) << 0             // 49-56: 变换矩阵
                << std::setw(8) << 0;            // 57-64: 标签显示
            writeSectionRecord(out, de1.str(), 'D', ++dirSeq);

            std::ostringstream de2;
            de2 << std::setw(8) << color       // 1-8:   颜色号 (256=ByLayer)
                << std::setw(8) << paramCount  // 9-16:  参数行数
                << std::setw(8) << entityType  // 17-24: 图元类型号(备用)
                << std::setw(8) << 0           // 25-32: 格式号
                << std::setw(8) << 0           // 33-40: 相关性
                << std::setw(8) << 0           // 41-48: 重量
                << std::setw(8) << 0           // 49-56: 节数
                << std::setw(8) << 0;           // 57-64: 标签
            writeSectionRecord(out, de2.str(), 'D', ++dirSeq);
        }

        // 写参数段（P）。首记录 1-8 列为类型号，续记录留空；参数在逗号边界跨行。
        int writeParameterData(std::ostream& out, int entityType, const std::string& params, int& paramSeq)
        {
            constexpr size_t kPrefixWidth = 8;
            constexpr size_t kDataWidth = 72;
            constexpr size_t kParamWidth = kDataWidth - kPrefixWidth;

            size_t offset = 0;
            bool firstRecord = true;
            int recordCount = 0;
            do
            {
                const size_t remaining = params.size() - offset;
                size_t chunkSize = std::min(kParamWidth, remaining);
                if (remaining > kParamWidth)
                {
                    const size_t end = offset + chunkSize;
                    const size_t comma = params.rfind(',', end - 1);
                    if (comma != std::string::npos && comma > offset)
                    {
                        chunkSize = comma - offset + 1;
                    }
                }

                std::string data(kPrefixWidth, ' ');
                if (firstRecord)
                {
                    std::ostringstream prefix;
                    prefix << std::setw(kPrefixWidth) << entityType;
                    data = prefix.str();
                    firstRecord = false;
                }
                data += params.substr(offset, chunkSize);
                writeSectionRecord(out, data, 'P', ++paramSeq);
                ++recordCount;
                offset += chunkSize;
            } while (offset < params.size());
            return recordCount;
        }

        void writeIgesEntity(std::ostream& dir, std::ostream& param, int entityType, const std::string& params,
            int& dirSeq, int& paramSeq)
        {
            // 首记录的类型号与第一个参数之间必须有逗号；旧调用方可能已带前导逗号。
            const std::string parameterText =
                (!params.empty() && params.front() == ',') ? params : "," + params;
            const int paramPointer = paramSeq + 1;
            const int paramCount = writeParameterData(param, entityType, parameterText, paramSeq);
            writeDirectoryEntry(dir, dirSeq, entityType, paramPointer, paramCount);
        }

        // 写终止段 (T)
        void writeTerminateSection(std::ostream& out, int dirLineCount, int paramLineCount)
        {
            std::ostringstream tLine;
            tLine << std::setw(8) << 1                // S 段行数
                  << std::setw(8) << 1                // G 段行数
                  << std::setw(8) << dirLineCount     // D 段行数
                  << std::setw(8) << paramLineCount;  // P 段行数

            std::string s = tLine.str();
            while (static_cast<int>(s.size()) < 72)
            {
                s += ' ';
            }
            s += 'T';
            while (static_cast<int>(s.size()) < 80)
            {
                s += ' ';
            }
            out << s << '\n';
        }

        // ---- 各类图元的 D+P 段收集 ----

        void addIgesLine(std::ostream& dir, std::ostream& param, const IrPoint2D& a, const IrPoint2D& b,
            int& dirSeq, int& paramSeq)
        {
            std::ostringstream params;
            // 标准 IGES 110：X1,Y1,Z1,X2,Y2,Z2，没有额外的 ZT 参数。
            params << igesDouble(a.x) << "," << igesDouble(a.y) << "," << igesDouble(0.0) << ","
                   << igesDouble(b.x) << "," << igesDouble(b.y) << "," << igesDouble(0.0) << ";";
            writeIgesEntity(dir, param, 110, params.str(), dirSeq, paramSeq);
        }

        void addIgesArc100(std::ostream& dir, std::ostream& param, const EntityInfo& info, int& dirSeq,
            int& paramSeq)
        {
            const double startX = info.arc.cx + info.arc.r * std::cos(info.arc.sa);
            const double startY = info.arc.cy + info.arc.r * std::sin(info.arc.sa);
            const double endX = info.arc.cx + info.arc.r * std::cos(info.arc.ea);
            const double endY = info.arc.cy + info.arc.r * std::sin(info.arc.ea);
            std::ostringstream params;
            // 标准 IGES 100：ZT,XC,YC,X1,Y1,X2,Y2；起止点由圆心、半径和角度求得。
            params << "0," << igesDouble(info.arc.cx) << "," << igesDouble(info.arc.cy) << ","
                   << igesDouble(startX) << "," << igesDouble(startY) << "," << igesDouble(endX) << ","
                   << igesDouble(endY) << ";";
            writeIgesEntity(dir, param, 100, params.str(), dirSeq, paramSeq);
        }

        void addIgesCircle100(std::ostream& dir, std::ostream& param, const EntityInfo& info, int& dirSeq,
            int& paramSeq)
        {
            const double startX = info.circle.cx + info.circle.r;
            std::ostringstream params;
            // 起止点重合的 100 圆弧表示整圆；本项目 UG 解析器也会将其还原为 Circle。
            params << "0," << igesDouble(info.circle.cx) << "," << igesDouble(info.circle.cy) << ","
                   << igesDouble(startX) << "," << igesDouble(info.circle.cy) << "," << igesDouble(startX) << ","
                   << igesDouble(info.circle.cy) << ";";
            writeIgesEntity(dir, param, 100, params.str(), dirSeq, paramSeq);
        }

        void addIgesEllipse104(std::ostream& dir, std::ostream& param, const EntityInfo& info, int& dirSeq,
            int& paramSeq)
        {
            std::ostringstream params;
            params << ",0," << igesDouble(info.ellipse.cx) << "," << igesDouble(info.ellipse.cy) << ","
                   << igesDouble(0.0) << "," << igesDouble(info.ellipse.rx * std::cos(info.ellipse.rot)) << ","
                   << igesDouble(info.ellipse.rx * std::sin(info.ellipse.rot)) << ","
                   << igesDouble(info.ellipse.ry / std::max(info.ellipse.rx, 1e-9)) << ","
                   << igesDouble(info.ellipse.sa) << "," << igesDouble(info.ellipse.ea) << ";";
            writeIgesEntity(dir, param, 104, params.str(), dirSeq, paramSeq);
        }

        /// IGES 106：折线（参数 = 闭合标志, 顶点数, x1,y1, ...）
        void addIgesPolyline106(std::ostream& dir, std::ostream& param, const std::vector<IrPoint2D>& points,
            bool closed, int& dirSeq, int& paramSeq)
        {
            if (points.size() < 2)
            {
                return;
            }
            std::ostringstream params;
            // IP=1 表示二维点对，随后是权威顶点数 N；闭合轮廓已在点序列末尾重复首点。
            params << "1," << points.size();
            for (const auto& p : points)
            {
                params << "," << igesDouble(p.x) << "," << igesDouble(p.y);
            }
            params << ";";
            writeIgesEntity(dir, param, 106, params.str(), dirSeq, paramSeq);
        }

        /// IGES 126：以离散点构造三次样条（与旧实现相同的参数布局）
        void addIgesSpline126(std::ostream& dir, std::ostream& param, const std::vector<IrPoint2D>& points,
            int degree, int& dirSeq, int& paramSeq)
        {
            if (points.size() < 2)
            {
                return;
            }
            const int segCount = static_cast<int>(points.size()) - 1;
            std::ostringstream params;
            params << "," << segCount << ",0,0,1,0,0," << std::max(1, degree) << "," << points.size();
            for (const auto& p : points)
            {
                params << "," << igesDouble(p.x) << "," << igesDouble(p.y);
            }
            params << ";";
            writeIgesEntity(dir, param, 126, params.str(), dirSeq, paramSeq);
        }

        /// 从 blob 读顶点 + bulge，展开成折线（IGES 106 用）。
        std::vector<IrPoint2D> ugReadContour(const FioExportDocument& document, const EntityInfo& info)
        {
            std::vector<IrPoint2D> points;
            const IrBlobReader vertices(document.extensionBlob, info.extensionDataOffset, info.extensionDataSize);
            if (!vertices.valid() || info.vertexCount == 0)
            {
                return points;
            }

            std::vector<IrPoint2D> control;
            control.reserve(info.vertexCount);
            for (uint32_t i = 0; i < info.vertexCount; ++i)
            {
                double x = 0.0;
                double y = 0.0;
                if (!vertices.readDouble(static_cast<size_t>(i) * 2, x) ||
                    !vertices.readDouble(static_cast<size_t>(i) * 2 + 1, y))
                {
                    break;
                }
                control.push_back(IrPoint2D{ x, y });
            }
            if (control.size() < 2)
            {
                return control;
            }

            const IrBlobReader bulges(document.extensionBlob, info.bulgeDataOffset, info.bulgeDataSize);
            const bool closed = info.type == EntityType::Polygon;
            points.push_back(control.front());
            for (size_t i = 0; i + 1 < control.size(); ++i)
            {
                double bulge = 0.0;
                if (bulges.valid())
                {
                    bulges.readDouble(i, bulge);
                }
                appendBulgePolyline(points, control[i], control[i + 1], bulge);
            }
            if (closed)
            {
                double bulge = 0.0;
                if (bulges.valid())
                {
                    bulges.readDouble(control.size() - 1, bulge);
                }
                appendBulgePolyline(points, control.back(), control.front(), bulge);
            }
            return points;
        }

        void addEntity(std::ostream& dir,
            std::ostream& param,
            const FioExportDocument& document,
            const EntityInfo& info,
            int& dirSeq,
            int& paramSeq);

        void addSmartLine(std::ostream& dir,
            std::ostream& param,
            const FioExportDocument& document,
            const EntityInfo& info,
            int& dirSeq,
            int& paramSeq)
        {
            const IrBlobReader data(document.extensionBlob, info.extensionDataOffset, info.extensionDataSize);
            if (!data.valid())
            {
                return;
            }
            const size_t segCount = data.doubleCount() / kSmartSegStride;
            for (size_t s = 0; s < segCount; ++s)
            {
                double record[kSmartSegStride] = {};
                bool ok = true;
                for (uint32_t k = 0; k < kSmartSegStride; ++k)
                {
                    ok = ok && data.readDouble(s * kSmartSegStride + k, record[k]);
                }
                if (!ok)
                {
                    break;
                }
                const auto kind = static_cast<SmartSegKind>(static_cast<int>(record[0]));
                if (kind == SmartSegKind::Line)
                {
                    addIgesLine(dir, param, IrPoint2D{ record[1], record[2] }, IrPoint2D{ record[3], record[4] },
                        dirSeq, paramSeq);
                }
                else if (kind == SmartSegKind::Bezier2)
                {
                    addIgesSpline126(dir,
                        param,
                        sampleQuadratic(IrPoint2D{ record[1], record[2] },
                            IrPoint2D{ record[3], record[4] },
                            IrPoint2D{ record[5], record[6] },
                            20),
                        2,
                        dirSeq,
                        paramSeq);
                }
                else if (kind == SmartSegKind::Bezier)
                {
                    addIgesSpline126(dir,
                        param,
                        sampleCubic(IrPoint2D{ record[1], record[2] },
                            IrPoint2D{ record[3], record[4] },
                            IrPoint2D{ record[5], record[6] },
                            IrPoint2D{ record[7], record[8] },
                            20),
                        3,
                        dirSeq,
                        paramSeq);
                }
            }
        }

        void addEntity(std::ostream& dir,
            std::ostream& param,
            const FioExportDocument& document,
            const EntityInfo& info,
            int& dirSeq,
            int& paramSeq)
        {
            switch (info.type)
            {
            case EntityType::Line:
                addIgesLine(dir,
                    param,
                    IrPoint2D{ info.line.x1, info.line.y1 },
                    IrPoint2D{ info.line.x2, info.line.y2 },
                    dirSeq,
                    paramSeq);
                break;
            case EntityType::Circle:
                addIgesCircle100(dir, param, info, dirSeq, paramSeq);
                break;
            case EntityType::Arc:
                addIgesArc100(dir, param, info, dirSeq, paramSeq);
                break;
            case EntityType::Ellipse:
                addIgesEllipse104(dir, param, info, dirSeq, paramSeq);
                break;
            case EntityType::Polygon:
            case EntityType::Polyline:
                addIgesPolyline106(dir,
                    param,
                    ugReadContour(document, info),
                    info.type == EntityType::Polygon,
                    dirSeq,
                    paramSeq);
                break;
            case EntityType::Bezier:
            {
                const IrPoint2D p0{ info.line.x1, info.line.y1 };
                const IrPoint2D c0{ info.bezier.c0x, info.bezier.c0y };
                const IrPoint2D c1{ info.bezier.c1x, info.bezier.c1y };
                const IrPoint2D p1{ info.bezier.ex, info.bezier.ey };
                addIgesSpline126(dir, param, sampleCubic(p0, c0, c1, p1, 20), 3, dirSeq, paramSeq);
                break;
            }
            case EntityType::Bezier2:
            {
                const IrPoint2D p0{ info.line.x1, info.line.y1 };
                const IrPoint2D c{ info.bezier2.cx, info.bezier2.cy };
                const IrPoint2D p1{ info.bezier2.ex, info.bezier2.ey };
                addIgesSpline126(dir, param, sampleQuadratic(p0, c, p1, 20), 2, dirSeq, paramSeq);
                break;
            }
            case EntityType::Nurbs:
            case EntityType::Spline:
            {
                const IrBlobReader data(document.extensionBlob,
                    info.extensionDataOffset,
                    info.extensionDataSize);
                constexpr int kSegCount = 40;
                std::vector<IrPoint2D> points;
                bool ok = data.valid() && info.nurbsCtrlPtCount >= 2;
                for (int i = 0; ok && i <= kSegCount; ++i)
                {
                    double x = 0.0;
                    double y = 0.0;
                    ok = evaluateNurbsCurve(data,
                        info.nurbsCtrlPtCount,
                        info.nurbsKnotCount,
                        info.nurbsDegree,
                        static_cast<double>(i) / kSegCount,
                        x,
                        y);
                    if (ok)
                    {
                        points.push_back(IrPoint2D{ x, y });
                    }
                }
                if (!ok)
                {
                    APR_WARNF("[UgWriter] NURBS %llu lacks valid control data, skipped",
                        static_cast<unsigned long long>(info.sourceId));
                    break;
                }
                addIgesSpline126(dir, param, points, std::max(1, info.nurbsDegree), dirSeq, paramSeq);
                break;
            }
            case EntityType::SmartLine:
                addSmartLine(dir, param, document, info, dirSeq, paramSeq);
                break;
            default:
                break;
            }
        }
    }  // namespace

    FileFormat UgWriter::format() const
    {
        return FileFormat::UG;
    }

    size_t UgWriter::formatName(char* buffer, size_t bufferSize) const
    {
        return copyToBuffer(buffer, bufferSize, "IGES 5.3 (UG/NX)");
    }

    size_t UgWriter::defaultExtension(char* buffer, size_t bufferSize) const
    {
        return copyToBuffer(buffer, bufferSize, "igs");
    }

    bool UgWriter::writeDocument(const char* filePath,
        const FioExportDocument& document,
        char* errorBuffer,
        size_t errorBufferSize)
    {
        if (filePath == nullptr || filePath[0] == '\0')
        {
            ugWriteError(errorBuffer, errorBufferSize, "Invalid file path: path is null or empty");
            return false;
        }
        if (document.entityCount == 0 || document.entities == nullptr)
        {
            ugWriteError(errorBuffer, errorBufferSize, "No entities to export");
            return false;
        }

        std::ostringstream dirStream;
        std::ostringstream paramStream;
        int dirSeq = 0;
        int paramSeq = 0;

        for (uint32_t i = 0; i < document.entityCount; ++i)
        {
            addEntity(dirStream, paramStream, document, document.entities[i], dirSeq, paramSeq);
        }

        if (dirSeq == 0)
        {
            ugWriteError(errorBuffer, errorBufferSize, "No supported entities to export as IGES");
            return false;
        }

        std::filesystem::path fsPath = std::filesystem::u8path(filePath);
        std::ofstream out(fsPath, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            ugWriteError(errorBuffer, errorBufferSize, std::string("Cannot open file for writing: ") + filePath);
            return false;
        }

        const auto writeSection = [&out](const std::string& content, char section) {
            std::string s = content;
            while (static_cast<int>(s.size()) < 72)
            {
                s += ' ';
            }
            s += section;
            while (static_cast<int>(s.size()) < 80)
            {
                s += ' ';
            }
            out << s << '\n';
        };

        // S 段
        writeSection("1H,", 'S');
        // G 段
        writeSection("1H,1HApr CAD,1HIGES,17,7,2,,1.0,2,0.00001,200.0,"
                     "100000,0.00001,0.0,1.0,0.01,1H,0.0,0.0;",
            'G');
        // D 段 + P 段
        out << dirStream.str();
        out << paramStream.str();
        // T 段
        writeTerminateSection(out, dirSeq, paramSeq);

        return true;
    }
}  // namespace Fio
