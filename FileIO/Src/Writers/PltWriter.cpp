#include "FileIO/Writers/PltWriter.h"

#include "IrBlobReader.h"
#include "IrGeometrySampling.h"
#include "IrNurbsEval.h"

#include "Log/AprLogger.h"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace Fio
{
    namespace
    {
        constexpr double kPluPerMm = 40.0;

        int toPlu(double mm)
        {
            return static_cast<int>(std::lround(mm * kPluPerMm));
        }

        void pltWriteError(char* buffer, size_t size, const std::string& message)
        {
            if (buffer == nullptr || size == 0)
            {
                return;
            }
            std::strncpy(buffer, message.c_str(), size - 1);
            buffer[size - 1] = '\0';
        }

        void penUp(std::ostringstream& out, const IrPoint2D& p)
        {
            out << "PU" << toPlu(p.x) << ',' << toPlu(p.y) << ";\n";
        }

        void penDown(std::ostringstream& out, const IrPoint2D& p)
        {
            out << "PD" << toPlu(p.x) << ',' << toPlu(p.y) << ";\n";
        }

        void drawPolyline(std::ostringstream& out, const std::vector<IrPoint2D>& points, bool close)
        {
            if (points.size() < 2)
            {
                return;
            }
            penUp(out, points.front());
            for (size_t i = 1; i < points.size(); ++i)
            {
                penDown(out, points[i]);
            }
            if (close)
            {
                penDown(out, points.front());
            }
        }

        /// 从 blob 读顶点 + bulge，展开成折线。
        std::vector<IrPoint2D> pltReadContour(const FioExportDocument& document, const EntityInfo& info)
        {
            std::vector<IrPoint2D> points;
            const IrBlobReader vertices(document.extensionBlob, info.extensionDataOffset, info.extensionDataSize);
            if (!vertices.valid() || info.vertexCount < 2 ||
                vertices.doubleCount() < static_cast<size_t>(info.vertexCount) * 2)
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

        void drawBezier(std::ostringstream& out,
            const IrPoint2D& p0,
            const IrPoint2D& c0,
            const IrPoint2D& c1,
            const IrPoint2D& p1)
        {
            drawPolyline(out, sampleCubic(p0, c0, c1, p1, 20), false);
        }

        void drawBezier2(std::ostringstream& out, const IrPoint2D& p0, const IrPoint2D& c, const IrPoint2D& p1)
        {
            drawPolyline(out, sampleQuadratic(p0, c, p1, 20), false);
        }

        bool drawNurbs(std::ostringstream& out, const FioExportDocument& document, const EntityInfo& info)
        {
            const IrBlobReader data(document.extensionBlob, info.extensionDataOffset, info.extensionDataSize);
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
                APR_WARNF("[PltWriter] NURBS %llu lacks valid control data, skipped",
                    static_cast<unsigned long long>(info.sourceId));
                return false;
            }
            drawPolyline(out, points, false);
            return !points.empty();
        }

        bool drawSmartLine(std::ostringstream& out, const FioExportDocument& document, const EntityInfo& info)
        {
            const IrBlobReader data(document.extensionBlob, info.extensionDataOffset, info.extensionDataSize);
            if (!data.valid())
            {
                return false;
            }
            bool produced = false;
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
                    produced = true;
                    drawPolyline(out, { IrPoint2D{ record[1], record[2] }, IrPoint2D{ record[3], record[4] } }, false);
                }
                else if (kind == SmartSegKind::Bezier2)
                {
                    produced = true;
                    drawBezier2(out,
                        IrPoint2D{ record[1], record[2] },
                        IrPoint2D{ record[3], record[4] },
                        IrPoint2D{ record[5], record[6] });
                }
                else if (kind == SmartSegKind::Bezier)
                {
                    produced = true;
                    drawBezier(out,
                        IrPoint2D{ record[1], record[2] },
                        IrPoint2D{ record[3], record[4] },
                        IrPoint2D{ record[5], record[6] },
                        IrPoint2D{ record[7], record[8] });
                }
            }
            return produced;
        }
    }  // namespace

    FileFormat PltWriter::format() const
    {
        return FileFormat::PLT;
    }

    size_t PltWriter::formatName(char* buffer, size_t bufferSize) const
    {
        return copyToBuffer(buffer, bufferSize, "HPGL PLT");
    }

    size_t PltWriter::defaultExtension(char* buffer, size_t bufferSize) const
    {
        return copyToBuffer(buffer, bufferSize, "plt");
    }

    bool PltWriter::writeDocument(const char* filePath,
        const FioExportDocument& document,
        char* errorBuffer,
        size_t errorBufferSize)
    {
        if (filePath == nullptr || filePath[0] == '\0')
        {
            pltWriteError(errorBuffer, errorBufferSize, "Invalid file path: path is null or empty");
            return false;
        }
        if (document.entityCount == 0 || document.entities == nullptr)
        {
            pltWriteError(errorBuffer, errorBufferSize, "No entities to export");
            return false;
        }

        std::ostringstream hpgl;
        hpgl << "IN;SP1;PU0,0;\n";

        int exported = 0;
        for (uint32_t ei = 0; ei < document.entityCount; ++ei)
        {
            const EntityInfo& info = document.entities[ei];
            switch (info.type)
            {
            case EntityType::Line:
            {
                drawPolyline(hpgl, { IrPoint2D{ info.line.x1, info.line.y1 },
                                      IrPoint2D{ info.line.x2, info.line.y2 } },
                    false);
                ++exported;
                break;
            }
            case EntityType::Circle:
            {
                if (info.circle.r <= 0.0)
                {
                    break;
                }
                hpgl << "PU" << toPlu(info.circle.cx + info.circle.r) << ',' << toPlu(info.circle.cy) << ";\n";
                hpgl << "CI" << toPlu(info.circle.r) << ";\n";
                ++exported;
                break;
            }
            case EntityType::Arc:
            {
                if (info.arc.r <= 0.0)
                {
                    break;
                }
                const double sx = info.arc.cx + info.arc.r * std::cos(info.arc.sa);
                const double sy = info.arc.cy + info.arc.r * std::sin(info.arc.sa);
                hpgl << "PU" << toPlu(sx) << ',' << toPlu(sy) << ";\n";
                hpgl << "AA" << toPlu(info.arc.cx) << ',' << toPlu(info.arc.cy) << ','
                     << static_cast<int>(std::lround((info.arc.ea - info.arc.sa) * 180.0 / kIrPi)) << ";\n";
                ++exported;
                break;
            }
            case EntityType::Polygon:
            case EntityType::Polyline:
            {
                const std::vector<IrPoint2D> points = pltReadContour(document, info);
                if (points.size() < 2)
                {
                    break;
                }
                drawPolyline(hpgl, points, false);
                ++exported;
                break;
            }
            case EntityType::Bezier:
            {
                drawBezier(hpgl,
                    IrPoint2D{ info.line.x1, info.line.y1 },
                    IrPoint2D{ info.bezier.c0x, info.bezier.c0y },
                    IrPoint2D{ info.bezier.c1x, info.bezier.c1y },
                    IrPoint2D{ info.bezier.ex, info.bezier.ey });
                ++exported;
                break;
            }
            case EntityType::Bezier2:
            {
                drawBezier2(hpgl,
                    IrPoint2D{ info.line.x1, info.line.y1 },
                    IrPoint2D{ info.bezier2.cx, info.bezier2.cy },
                    IrPoint2D{ info.bezier2.ex, info.bezier2.ey });
                ++exported;
                break;
            }
            case EntityType::Nurbs:
            case EntityType::Spline:
            {
                if (drawNurbs(hpgl, document, info))
                {
                    ++exported;
                }
                break;
            }
            case EntityType::SmartLine:
            {
                if (drawSmartLine(hpgl, document, info))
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
            pltWriteError(errorBuffer, errorBufferSize, "No supported entities to export as PLT");
            return false;
        }

        hpgl << "PU0,0;SP0;\n";

        std::filesystem::path fsPath = std::filesystem::u8path(filePath);
        std::ofstream out(fsPath, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            pltWriteError(errorBuffer, errorBufferSize, std::string("Cannot open file for writing: ") + filePath);
            return false;
        }

        out << hpgl.str();
        return true;
    }
}  // namespace Fio
