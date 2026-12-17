#include "FileIO/Writers/SvgWriter.h"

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
        // 二维点与曲线采样来自 IrGeometrySampling（不依赖 Utility / Engine）
        using Pt = IrPoint2D;

        void svgWriteError(char* buffer, size_t size, const std::string& message)
        {
            if (buffer == nullptr || size == 0)
            {
                return;
            }
            std::strncpy(buffer, message.c_str(), size - 1);
            buffer[size - 1] = '\0';
        }

        struct SvgRgb
        {
            uint8_t r{ 0 };
            uint8_t g{ 0 };
            uint8_t b{ 0 };
        };

        SvgRgb svgRgbFromArgb(uint32_t argb)
        {
            return SvgRgb{ static_cast<uint8_t>((argb >> 16) & 0xFF),
                static_cast<uint8_t>((argb >> 8) & 0xFF),
                static_cast<uint8_t>(argb & 0xFF) };
        }

        std::string svgColorToHex(const SvgRgb& color)
        {
            std::ostringstream oss;
            oss << '#' << std::hex << std::setfill('0') << std::setw(2) << static_cast<int>(color.r) << std::setw(2)
                << static_cast<int>(color.g) << std::setw(2) << static_cast<int>(color.b);
            return oss.str();
        }

        std::string strokeOf(const EntityInfo& info, const IrLayerInfo* layer)
        {
            if (info.colorPolicy == static_cast<uint8_t>(EntityColorPolicy::Explicit) && info.color != 0)
            {
                return svgColorToHex(svgRgbFromArgb(info.color));
            }
            if (layer != nullptr)
            {
                return svgColorToHex(svgRgbFromArgb(layer->color));
            }
            return "#000000";
        }

        const IrLayerInfo* findLayer(const FioExportDocument& document, uint32_t sourceId)
        {
            for (uint32_t i = 0; i < document.layerCount; ++i)
            {
                if (document.layers[i].sourceId == sourceId)
                {
                    return &document.layers[i];
                }
            }
            return nullptr;
        }

        /// 模型坐标 → SVG 坐标（Y 翻转）
        Pt toSvg(double x, double y, double offsetX, double offsetY)
        {
            return Pt{ x + offsetX, offsetY - y };
        }

        void writePolyline(std::ostringstream& body,
            const std::string& attrs,
            const std::vector<Pt>& points,
            bool closed)
        {
            if (points.size() < 2)
            {
                return;
            }
            body << (closed ? "<polygon " : "<polyline ") << attrs << " points=\"";
            for (const auto& p : points)
            {
                body << p.x << ',' << p.y << ' ';
            }
            body << "\"/>\n";
        }

        /// bulge = tan(θ/4)：把一段圆弧写成 SVG 的 A 命令。
        /// 模型空间逆时针（bulge > 0）在 SVG 的 Y 翻转后视觉上是顺时针，故 sweep = 1。
        void appendBulgeArc(std::ostringstream& d,
            const Pt& p0,
            const Pt& p1,
            double bulge)
        {
            if (!std::isfinite(bulge) || std::fabs(bulge) < 1e-12)
            {
                d << " L " << p1.x << ' ' << p1.y;
                return;
            }
            const double theta = 4.0 * std::atan(bulge);
            const double dx = p1.x - p0.x;
            const double dy = p1.y - p0.y;
            const double chord = std::sqrt(dx * dx + dy * dy);
            if (!(chord > 0.0) || !std::isfinite(theta))
            {
                d << " L " << p1.x << ' ' << p1.y;
                return;
            }
            const double radius = chord / (2.0 * std::sin(std::fabs(theta) / 2.0));
            const int largeArc = std::fabs(theta) > kIrPi ? 1 : 0;
            const int sweep = bulge > 0.0 ? 1 : 0;
            d << " A " << radius << ' ' << radius << " 0 " << largeArc << ' ' << sweep << ' ' << p1.x << ' '
              << p1.y;
        }

    }  // namespace

    FileFormat SvgWriter::format() const
    {
        return FileFormat::SVG;
    }

    size_t SvgWriter::formatName(char* buffer, size_t bufferSize) const
    {
        return copyToBuffer(buffer, bufferSize, "SVG");
    }

    size_t SvgWriter::defaultExtension(char* buffer, size_t bufferSize) const
    {
        return copyToBuffer(buffer, bufferSize, "svg");
    }

    bool SvgWriter::writeDocument(const char* filePath,
        const FioExportDocument& document,
        char* errorBuffer,
        size_t errorBufferSize)
    {
        if (filePath == nullptr || filePath[0] == '\0')
        {
            svgWriteError(errorBuffer, errorBufferSize, "Invalid file path: path is null or empty");
            return false;
        }
        if (document.entityCount == 0 || document.entities == nullptr)
        {
            svgWriteError(errorBuffer, errorBufferSize, "No entities to export");
            return false;
        }

        double minX = 0.0;
        double minY = 0.0;
        double maxX = 100.0;
        double maxY = 100.0;
        if (document.hasBBox)
        {
            minX = document.bboxMinX;
            minY = document.bboxMinY;
            maxX = document.bboxMaxX;
            maxY = document.bboxMaxY;
        }

        const double margin = 5.0;
        const double width = (maxX - minX) + margin * 2.0;
        const double height = (maxY - minY) + margin * 2.0;
        const double offsetX = -minX + margin;
        const double offsetY = maxY + margin;

        std::ostringstream body;
        body.imbue(std::locale::classic());  // SVG 坐标小数点必须是 '.'，不随系统 locale 变化
        int exported = 0;

        for (uint32_t ei = 0; ei < document.entityCount; ++ei)
        {
            const EntityInfo& info = document.entities[ei];
            const IrLayerInfo* layer = findLayer(document, info.layerSourceId);
            const std::string attrs =
                "fill=\"none\" stroke=\"" + strokeOf(info, layer) + "\" stroke-width=\"2\"";

            switch (info.type)
            {
            case EntityType::Line:
            {
                writePolyline(body,
                    attrs,
                    { toSvg(info.line.x1, info.line.y1, offsetX, offsetY),
                        toSvg(info.line.x2, info.line.y2, offsetX, offsetY) },
                    false);
                ++exported;
                break;
            }
            case EntityType::Circle:
            {
                const Pt center = toSvg(info.circle.cx, info.circle.cy, offsetX, offsetY);
                body << "<circle " << attrs << " cx=\"" << center.x << '"' << " cy=\"" << center.y << '"' << " r=\""
                     << info.circle.r << "\"/>\n";
                ++exported;
                break;
            }
            case EntityType::Arc:
            {
                const double sweep = info.arc.ea - info.arc.sa;
                const int largeArc = std::abs(sweep) > kIrPi ? 1 : 0;
                const double sx = info.arc.cx + info.arc.r * std::cos(info.arc.sa);
                const double sy = info.arc.cy + info.arc.r * std::sin(info.arc.sa);
                const double ex = info.arc.cx + info.arc.r * std::cos(info.arc.ea);
                const double ey = info.arc.cy + info.arc.r * std::sin(info.arc.ea);
                const Pt start = toSvg(sx, sy, offsetX, offsetY);
                const Pt end = toSvg(ex, ey, offsetX, offsetY);

                // SVG 中 Y 轴翻转，扫掠方向相反：模型逆时针 → SVG sweep flag 0。
                const int sweepFlag = (sweep >= 0) ? 0 : 1;
                body << "<path " << attrs << " d=\"M " << start.x << ' ' << start.y << " A " << info.arc.r << ' '
                     << info.arc.r << " 0 " << largeArc << ' ' << sweepFlag << ' ' << end.x << ' ' << end.y << "\"/>\n";
                ++exported;
                break;
            }
            case EntityType::Ellipse:
            {
                const Pt center = toSvg(info.ellipse.cx, info.ellipse.cy, offsetX, offsetY);
                body << "<ellipse " << attrs << " cx=\"" << center.x << '"' << " cy=\"" << center.y << '"' << " rx=\""
                     << info.ellipse.rx << '"' << " ry=\"" << info.ellipse.ry << '"' << " transform=\"rotate("
                     << (-info.ellipse.rot * 180.0 / kIrPi) << ' ' << center.x << ' ' << center.y << ")\"/>\n";
                ++exported;
                break;
            }
            case EntityType::Polygon:
            case EntityType::Polyline:
            {
                const IrBlobReader vertices(document.extensionBlob,
                    info.extensionDataOffset,
                    info.extensionDataSize);
                if (!vertices.valid() || info.vertexCount < 2 ||
                    vertices.doubleCount() < static_cast<size_t>(info.vertexCount) * 2)
                {
                    APR_WARNF("[SvgWriter] Entity %llu has no valid vertex data, skipped",
                        static_cast<unsigned long long>(info.sourceId));
                    break;
                }

                std::vector<Pt> points;
                points.reserve(info.vertexCount);
                for (uint32_t i = 0; i < info.vertexCount; ++i)
                {
                    double x = 0.0;
                    double y = 0.0;
                    if (!vertices.readDouble(static_cast<size_t>(i) * 2, x) ||
                        !vertices.readDouble(static_cast<size_t>(i) * 2 + 1, y))
                    {
                        break;
                    }
                    points.push_back(toSvg(x, y, offsetX, offsetY));
                }

                const IrBlobReader bulges(document.extensionBlob, info.bulgeDataOffset, info.bulgeDataSize);
                const bool closed = info.type == EntityType::Polygon;
                if (bulges.valid() && points.size() >= 2)
                {
                    std::ostringstream d;
                    d.imbue(std::locale::classic());
                    d << "M " << points[0].x << ' ' << points[0].y;
                    for (size_t i = 0; i + 1 < points.size(); ++i)
                    {
                        double bulge = 0.0;
                        bulges.readDouble(i, bulge);
                        appendBulgeArc(d, points[i], points[i + 1], bulge);
                    }
                    if (closed)
                    {
                        double bulge = 0.0;
                        bulges.readDouble(points.size() - 1, bulge);
                        appendBulgeArc(d, points.back(), points.front(), bulge);
                    }
                    body << "<path " << attrs << " d=\"" << d.str() << "\"/>\n";
                }
                else
                {
                    writePolyline(body, attrs, points, closed);
                }
                ++exported;
                break;
            }
            case EntityType::Bezier:
            {
                const Pt p0 = toSvg(info.line.x1, info.line.y1, offsetX, offsetY);
                const Pt c0 = toSvg(info.bezier.c0x, info.bezier.c0y, offsetX, offsetY);
                const Pt c1 = toSvg(info.bezier.c1x, info.bezier.c1y, offsetX, offsetY);
                const Pt p1 = toSvg(info.bezier.ex, info.bezier.ey, offsetX, offsetY);
                body << "<path " << attrs << " d=\"M " << p0.x << ' ' << p0.y << " C " << c0.x << ' ' << c0.y << ' '
                     << c1.x << ' ' << c1.y << ' ' << p1.x << ' ' << p1.y << "\"/>\n";
                ++exported;
                break;
            }
            case EntityType::Bezier2:
            {
                const Pt p0 = toSvg(info.line.x1, info.line.y1, offsetX, offsetY);
                const Pt c = toSvg(info.bezier2.cx, info.bezier2.cy, offsetX, offsetY);
                const Pt p1 = toSvg(info.bezier2.ex, info.bezier2.ey, offsetX, offsetY);
                const std::vector<Pt> points = sampleQuadratic(p0, c, p1, 20);
                writePolyline(body, attrs, points, false);
                ++exported;
                break;
            }
            case EntityType::Nurbs:
            case EntityType::Spline:
            {
                const IrBlobReader data(document.extensionBlob,
                    info.extensionDataOffset,
                    info.extensionDataSize);
                constexpr int kSegCount = 40;
                std::vector<Pt> points;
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
                        points.push_back(toSvg(x, y, offsetX, offsetY));
                    }
                }
                if (!ok)
                {
                    APR_WARNF("[SvgWriter] NURBS %llu lacks valid control data, skipped",
                        static_cast<unsigned long long>(info.sourceId));
                    break;
                }
                writePolyline(body, attrs, points, false);
                ++exported;
                break;
            }
            case EntityType::SmartLine:
            {
                const IrBlobReader data(document.extensionBlob,
                    info.extensionDataOffset,
                    info.extensionDataSize);
                if (!data.valid())
                {
                    break;
                }
                const size_t segCount = data.doubleCount() / kSmartSegStride;
                bool produced = false;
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
                        produced = true;
                        writePolyline(body,
                            attrs,
                            { toSvg(record[1], record[2], offsetX, offsetY),
                                toSvg(record[3], record[4], offsetX, offsetY) },
                            false);
                    }
                    else if (kind == SmartSegKind::Bezier2)
                    {
                        produced = true;
                        const Pt p0 = toSvg(record[1], record[2], offsetX, offsetY);
                        const Pt c = toSvg(record[3], record[4], offsetX, offsetY);
                        const Pt p1 = toSvg(record[5], record[6], offsetX, offsetY);
                        writePolyline(body, attrs, sampleQuadratic(p0, c, p1, 20), false);
                    }
                    else if (kind == SmartSegKind::Bezier)
                    {
                        produced = true;
                        const Pt p0 = toSvg(record[1], record[2], offsetX, offsetY);
                        const Pt c0 = toSvg(record[3], record[4], offsetX, offsetY);
                        const Pt c1 = toSvg(record[5], record[6], offsetX, offsetY);
                        const Pt p1 = toSvg(record[7], record[8], offsetX, offsetY);
                        writePolyline(body, attrs, sampleCubic(p0, c0, c1, p1, 20), false);
                    }
                }
                if (produced)
                {
                    ++exported;
                }
                break;
            }
            default:
                break;
            }
        }

        if (exported == 0)
        {
            svgWriteError(errorBuffer, errorBufferSize, "No supported entities to export as SVG");
            return false;
        }

        std::filesystem::path fsPath = std::filesystem::u8path(filePath);
        std::ofstream out(fsPath, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            svgWriteError(errorBuffer, errorBufferSize, std::string("Cannot open file for writing: ") + filePath);
            return false;
        }

        out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            << "<svg xmlns=\"http://www.w3.org/2000/svg\""
            << " width=\"" << width << "\" height=\"" << height << "\""
            << " viewBox=\"0 0 " << width << ' ' << height << "\">\n"
            << body.str() << "</svg>\n";

        return true;
    }
}  // namespace Fio
