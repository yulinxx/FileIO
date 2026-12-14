#include "FileIO/Writers/DxfFileWriter.h"

#include "IrBlobReader.h"

#include "Log/AprLogger.h"

#include "drw_objects.h"
#include "drw_textcodec.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace Fio
{
    namespace
    {
        constexpr size_t kMaxLayerNameBytes = 255;

        void writeError(char* buffer, size_t size, const std::string& message)
        {
            if (buffer == nullptr || size == 0)
            {
                return;
            }
            std::strncpy(buffer, message.c_str(), size - 1);
            buffer[size - 1] = '\0';
        }

        void writePair(std::ostream& out, int code, const std::string& value)
        {
            out << code << '\n' << value << '\n';
        }

        void writePair(std::ostream& out, int code, double value)
        {
            out << code << '\n' << value << '\n';
        }

        /// 整型组码必须走这个重载：走 double 重载时大整数会被 defaultfloat 的
        /// 6 位有效数字写成科学计数法（如 16711680 → "1.67117e+07"），DXF 直接损坏
        void writePair(std::ostream& out, int code, int value)
        {
            out << code << '\n' << value << '\n';
        }

        /// 是否全部为 ASCII 字节（含空串）
        bool isAsciiText(const std::string& text)
        {
            for (unsigned char ch : text)
            {
                if (ch >= 0x80)
                {
                    return false;
                }
            }
            return true;
        }

        /// DXF 文本编码器：非 ASCII 字符统一转成 $DWGCODEPAGE 声明的 ANSI_936（GBK）。
        ///
        /// 本写出器只产出 R12 形状的文档，R12 下的字符串按 $DWGCODEPAGE 解释。
        /// 编码器按线程持有：导出可能发生在后台线程；每次写文档开头调用 reset()。
        class DxfTextEncoder
        {
        public:
            DxfTextEncoder()
            {
                m_codec.setVersion(DRW::AC1009, true);
                m_codec.setCodePage("ANSI_936", true);
            }

            void reset()
            {
                m_sawNonAscii = false;
                m_lossy = false;
            }

            std::string encode(const std::string& utf8)
            {
                if (isAsciiText(utf8))
                {
                    return utf8;
                }
                m_sawNonAscii = true;
                const std::string encoded = m_codec.fromUtf8(utf8);
                // 反查一次：GBK 无法表示的字符会被替换，必须能让调用方知道
                if (m_codec.toUtf8(encoded) != utf8)
                {
                    m_lossy = true;
                }
                return encoded;
            }

            bool sawNonAscii() const
            {
                return m_sawNonAscii;
            }

            bool lossy() const
            {
                return m_lossy;
            }

        private:
            DRW_TextCodec m_codec;
            bool m_sawNonAscii{ false };
            bool m_lossy{ false };
        };

        DxfTextEncoder& dxfEncoder()
        {
            thread_local DxfTextEncoder encoder;
            return encoder;
        }

        std::string encodeDxfText(const std::string& utf8)
        {
            return dxfEncoder().encode(utf8);
        }

        /// RGB → 最接近的 ACI 索引（1-255）。
        int nearestAci(uint8_t r, uint8_t g, uint8_t b)
        {
            int best = 7;
            long bestDistance = std::numeric_limits<long>::max();
            for (int index = 1; index <= 255; ++index)
            {
                const auto& c = DRW::dxfColors[index];
                const long dr = static_cast<long>(c[0]) - static_cast<long>(r);
                const long dg = static_cast<long>(c[1]) - static_cast<long>(g);
                const long db = static_cast<long>(c[2]) - static_cast<long>(b);
                const long distance = dr * dr + dg * dg + db * db;
                if (distance < bestDistance)
                {
                    bestDistance = distance;
                    best = index;
                    if (distance == 0)
                    {
                        break;
                    }
                }
            }
            return best;
        }

        void writeTrueColor(std::ostream& out, uint8_t r, uint8_t g, uint8_t b)
        {
            const int rgb = (static_cast<int>(r) << 16) | (static_cast<int>(g) << 8) | static_cast<int>(b);
            writePair(out, 420, rgb);
        }

        struct Rgb
        {
            uint8_t r{ 0 };
            uint8_t g{ 0 };
            uint8_t b{ 0 };
        };

        Rgb rgbFromArgb(uint32_t argb)
        {
            return Rgb{ static_cast<uint8_t>((argb >> 16) & 0xFF),
                static_cast<uint8_t>((argb >> 8) & 0xFF),
                static_cast<uint8_t>(argb & 0xFF) };
        }

        /// 图层表记录：颜色 + 可见性
        struct LayerRecord
        {
            Rgb color{};
            bool visible{ true };
        };

        using LayerIdMap = std::unordered_map<uint32_t, const IrLayerInfo*>;

        const IrLayerInfo* findLayer(const LayerIdMap& layers, uint32_t sourceId)
        {
            const auto it = layers.find(sourceId);
            return it != layers.end() ? it->second : nullptr;
        }

        std::string layerNameOf(const IrLayerInfo* layer)
        {
            if (layer == nullptr)
            {
                return "0";
            }
            // 不信任 IR 的终止符：冻结契约声明 name[256] 含 NUL，但畸形输入可能没有。
            size_t length = 0;
            while (length < sizeof(layer->name) && layer->name[length] != '\0')
            {
                ++length;
            }
            return length == 0 ? "0" : std::string(layer->name, length);
        }

        /// 图元公共头：类型 + 所属图层 +（必要时）显式颜色。
        ///
        /// 颜色只在 colorPolicy == Explicit 时写出，保持 BYLAYER 语义，
        /// 这样文件回到软件里后改图层颜色仍能带动这些图元。
        void writeEntityHeader(std::ostream& out, const char* type, const EntityInfo& info, const IrLayerInfo* layer)
        {
            writePair(out, 0, std::string(type));
            writePair(out, 8, encodeDxfText(layerNameOf(layer)));
            if (info.colorPolicy == static_cast<uint8_t>(EntityColorPolicy::Explicit) && info.color != 0)
            {
                const Rgb rgb = rgbFromArgb(info.color);
                writeTrueColor(out, rgb.r, rgb.g, rgb.b);
            }
        }

        /// 校验所有图层名（DXF 编码与 UTF-8 字节数都不能超过 255）。
        ///
        /// 导入侧契约 IrLayerInfo::name[256] 含结尾 NUL，超过 255 字节会被静默截断，
        /// 往返后图层名就变了。该字段是冻结 ABI，不能扩；改为在写文件之前拒绝。
        bool validateLayerNames(const std::map<std::string, LayerRecord>& layers, std::string& error)
        {
            for (const auto& [name, record] : layers)
            {
                (void)record;
                const size_t utf8Bytes = name.size();
                if (utf8Bytes > kMaxLayerNameBytes)
                {
                    std::ostringstream oss;
                    oss << "Layer name too long: \"" << name << "\" is " << utf8Bytes
                        << " bytes in UTF-8 (limit " << kMaxLayerNameBytes
                        << " bytes). Rename the layer to fewer bytes.";
                    error = oss.str();
                    return false;
                }

                const size_t dxfBytes = encodeDxfText(name).size();
                if (dxfBytes > kMaxLayerNameBytes)
                {
                    std::ostringstream oss;
                    oss << "Layer name too long: \"" << name << "\" is " << dxfBytes
                        << " bytes in DXF encoding (limit " << kMaxLayerNameBytes
                        << " bytes). Rename the layer to fewer bytes.";
                    error = oss.str();
                    return false;
                }
            }
            return true;
        }

        /// 收集被图元引用的图层（按名字去重、map 保证输出顺序稳定）。
        /// sourceId 为 0 的图元落到默认图层 "0"。
        std::map<std::string, LayerRecord> collectLayers(const FioExportDocument& document, const LayerIdMap& layers)
        {
            std::map<std::string, LayerRecord> table;
            for (uint32_t i = 0; i < document.entityCount; ++i)
            {
                const EntityInfo& info = document.entities[i];
                const IrLayerInfo* layer = findLayer(layers, info.layerSourceId);
                const std::string name = layerNameOf(layer);

                LayerRecord record;
                if (layer != nullptr)
                {
                    record.color = rgbFromArgb(layer->color);
                    record.visible = layer->visible;
                }
                table.emplace(name, record);
            }
            if (table.empty())
            {
                table.emplace("0", LayerRecord{});
            }
            return table;
        }

        void writeLayerTable(std::ostream& out, const std::map<std::string, LayerRecord>& layers)
        {
            writePair(out, 0, "SECTION");
            writePair(out, 2, "TABLES");
            writePair(out, 0, "TABLE");
            writePair(out, 2, "LAYER");
            writePair(out, 70, static_cast<int>(layers.size()));

            for (const auto& [name, record] : layers)
            {
                writePair(out, 0, "LAYER");
                writePair(out, 2, encodeDxfText(name));
                // 70 组码：bit0 = 冻结（不可见），bit2 = 锁定。这里只映射可见性；
                // 「关层」的另一套语义（62 组码取负）不混用，否则读方会得到负 ACI 颜色。
                writePair(out, 70, record.visible ? 0 : 1);
                writePair(out, 62, nearestAci(record.color.r, record.color.g, record.color.b));
                writeTrueColor(out, record.color.r, record.color.g, record.color.b);
                writePair(out, 6, "CONTINUOUS");
            }

            writePair(out, 0, "ENDTAB");
            writePair(out, 0, "ENDSEC");
        }

        /// 是否含非 ASCII 字符串（决定是否写 $DWGCODEPAGE）
        bool needsCodepage(const FioExportDocument& document, const std::map<std::string, LayerRecord>& layers)
        {
            for (const auto& [name, record] : layers)
            {
                (void)record;
                if (!isAsciiText(name))
                {
                    return true;
                }
            }
            for (uint32_t i = 0; i < document.entityCount; ++i)
            {
                const EntityInfo& info = document.entities[i];
                if (info.type == EntityType::Text && !isAsciiText(info.text.text))
                {
                    return true;
                }
            }
            return false;
        }

        template <typename Eval>
        void writeSampledCurve(std::ostream& out,
            const EntityInfo& info,
            const IrLayerInfo* layer,
            int segCount,
            bool closed,
            Eval eval)
        {
            writeEntityHeader(out, "LWPOLYLINE", info, layer);
            writePair(out, 90, segCount + 1);
            writePair(out, 70, closed ? 1 : 0);
            for (int i = 0; i <= segCount; ++i)
            {
                const double t = static_cast<double>(i) / segCount;
                double x = 0.0;
                double y = 0.0;
                eval(t, x, y);
                writePair(out, 10, x);
                writePair(out, 20, y);
            }
        }

        int findKnotSpan(int degree, int ctrlCount, const std::vector<double>& knots, double t)
        {
            const int n = ctrlCount - 1;
            if (t >= knots[static_cast<size_t>(n) + 1])
            {
                return n;
            }
            if (t <= knots[static_cast<size_t>(degree)])
            {
                return degree;
            }
            int low = degree;
            int high = n + 1;
            int mid = (low + high) / 2;
            while (t < knots[static_cast<size_t>(mid)] || t >= knots[static_cast<size_t>(mid) + 1])
            {
                if (t < knots[static_cast<size_t>(mid)])
                {
                    high = mid;
                }
                else
                {
                    low = mid;
                }
                mid = (low + high) / 2;
            }
            return mid;
        }

        void basisFunctions(int span, double t, int degree, const std::vector<double>& knots, std::vector<double>& out)
        {
            out.assign(static_cast<size_t>(degree) + 1, 0.0);
            std::vector<double> left(static_cast<size_t>(degree) + 1, 0.0);
            std::vector<double> right(static_cast<size_t>(degree) + 1, 0.0);
            out[0] = 1.0;
            for (int j = 1; j <= degree; ++j)
            {
                left[static_cast<size_t>(j)] = t - knots[static_cast<size_t>(span) + 1 - static_cast<size_t>(j)];
                right[static_cast<size_t>(j)] = knots[static_cast<size_t>(span) + static_cast<size_t>(j)] - t;
                double saved = 0.0;
                for (int r = 0; r < j; ++r)
                {
                    const double denom = right[static_cast<size_t>(r) + 1] + left[static_cast<size_t>(j - r)];
                    const double temp = (denom != 0.0) ? out[static_cast<size_t>(r)] / denom : 0.0;
                    out[static_cast<size_t>(r)] = saved + right[static_cast<size_t>(r) + 1] * temp;
                    saved = left[static_cast<size_t>(j - r)] * temp;
                }
                out[static_cast<size_t>(j)] = saved;
            }
        }

        /// 用 IR 的 [控制点][节点][权重] 布局求 NURBS 上一点（de Boor 基函数求和）。
        /// 节点或控制点不足时返回 false，调用方退化为控制多边形。
        bool evaluateNurbs(const IrBlobReader& data,
            uint32_t ctrlCount,
            uint32_t knotCount,
            int degree,
            double t,
            double& outX,
            double& outY)
        {
            if (ctrlCount < 2 || degree < 1 || knotCount < ctrlCount + static_cast<uint32_t>(degree) + 1)
            {
                return false;
            }

            std::vector<double> ctrl(static_cast<size_t>(ctrlCount) * 2, 0.0);
            for (size_t i = 0; i < ctrl.size(); ++i)
            {
                if (!data.readDouble(i, ctrl[i]))
                {
                    return false;
                }
            }

            std::vector<double> knots(knotCount, 0.0);
            for (size_t i = 0; i < knots.size(); ++i)
            {
                if (!data.readDouble(ctrl.size() + i, knots[i]))
                {
                    return false;
                }
            }

            std::vector<double> weights(ctrlCount, 1.0);
            for (size_t i = 0; i < weights.size(); ++i)
            {
                double w = 1.0;
                if (!data.readDouble(ctrl.size() + knots.size() + i, w))
                {
                    break;
                }
                weights[i] = (w > 0.0) ? w : 1.0;
            }

            const int n = static_cast<int>(ctrlCount) - 1;
            const double tMin = knots[static_cast<size_t>(degree)];
            const double tMax = knots[static_cast<size_t>(n) + 1];
            if (!(tMax > tMin))
            {
                return false;
            }
            const double u = tMin + std::clamp(t, 0.0, 1.0) * (tMax - tMin - 1e-12);
            const int span = findKnotSpan(degree, static_cast<int>(ctrlCount), knots, u);

            std::vector<double> basis;
            basisFunctions(span, u, degree, knots, basis);

            double sumWeight = 0.0;
            double sumX = 0.0;
            double sumY = 0.0;
            for (int j = 0; j <= degree; ++j)
            {
                const int index = span - degree + j;
                if (index < 0 || index > n)
                {
                    continue;
                }
                const double w = weights[static_cast<size_t>(index)] * basis[static_cast<size_t>(j)];
                sumWeight += w;
                sumX += w * ctrl[static_cast<size_t>(index) * 2];
                sumY += w * ctrl[static_cast<size_t>(index) * 2 + 1];
            }
            if (sumWeight == 0.0)
            {
                return false;
            }
            outX = sumX / sumWeight;
            outY = sumY / sumWeight;
            return true;
        }
    }  // namespace

    FileFormat DxfFileWriter::format() const
    {
        return FileFormat::DXF;
    }

    size_t DxfFileWriter::formatName(char* buffer, size_t bufferSize) const
    {
        return copyToBuffer(buffer, bufferSize, "AutoCAD DXF");
    }

    size_t DxfFileWriter::defaultExtension(char* buffer, size_t bufferSize) const
    {
        return copyToBuffer(buffer, bufferSize, "dxf");
    }

    bool DxfFileWriter::writeDocument(const char* filePath,
        const FioExportDocument& document,
        char* errorBuffer,
        size_t errorBufferSize)
    {
        if (filePath == nullptr || filePath[0] == '\0')
        {
            writeError(errorBuffer, errorBufferSize, "Invalid file path: path is null or empty");
            return false;
        }
        if (document.entityCount == 0 || document.entities == nullptr)
        {
            writeError(errorBuffer, errorBufferSize, "No entities to export");
            return false;
        }

        dxfEncoder().reset();

        // 图层索引：sourceId → IrLayerInfo；越界引用在打开文件之前就报错。
        LayerIdMap layerIds;
        for (uint32_t i = 0; i < document.layerCount; ++i)
        {
            layerIds[document.layers[i].sourceId] = &document.layers[i];
        }
        for (uint32_t i = 0; i < document.entityCount; ++i)
        {
            const uint32_t sourceId = document.entities[i].layerSourceId;
            if (sourceId != 0 && layerIds.find(sourceId) == layerIds.end())
            {
                std::ostringstream oss;
                oss << "Entity " << (i + 1) << " references missing layer id " << sourceId;
                writeError(errorBuffer, errorBufferSize, oss.str());
                return false;
            }
        }

        const std::map<std::string, LayerRecord> layers = collectLayers(document, layerIds);

        std::string layerNameError;
        if (!validateLayerNames(layers, layerNameError))
        {
            writeError(errorBuffer, errorBufferSize, layerNameError);
            return false;
        }
        // 校验过程会设置编码器的 sawNonAscii，重新 reset 保证后续写出状态干净
        dxfEncoder().reset();
        const bool writeCodepage = needsCodepage(document, layers);

        std::filesystem::path fsPath = std::filesystem::u8path(filePath);
        std::ofstream out(fsPath, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            writeError(errorBuffer, errorBufferSize, std::string("Cannot open file for writing: ") + filePath);
            return false;
        }

        // 默认精度只有 6 位有效数字，坐标会被静默截断；DXF 组码值全部按文本解析。
        out.imbue(std::locale::classic());
        out << std::setprecision(15);

        writePair(out, 0, "SECTION");
        writePair(out, 2, "HEADER");
        writePair(out, 9, "$ACADVER");
        writePair(out, 1, "AC1009");
        if (writeCodepage)
        {
            writePair(out, 9, "$DWGCODEPAGE");
            writePair(out, 3, "ANSI_936");
        }
        writePair(out, 0, "ENDSEC");

        // TABLES 段必须在 ENTITIES 之前：DXF 规范要求图层表先于引用它的图元
        writeLayerTable(out, layers);

        writePair(out, 0, "SECTION");
        writePair(out, 2, "ENTITIES");

        int exported = 0;
        for (uint32_t ei = 0; ei < document.entityCount; ++ei)
        {
            const EntityInfo& info = document.entities[ei];
            const IrLayerInfo* layer = findLayer(layerIds, info.layerSourceId);

            switch (info.type)
            {
            case EntityType::Line:
            {
                writeEntityHeader(out, "LINE", info, layer);
                writePair(out, 10, info.line.x1);
                writePair(out, 20, info.line.y1);
                writePair(out, 30, 0.0);
                writePair(out, 11, info.line.x2);
                writePair(out, 21, info.line.y2);
                writePair(out, 31, 0.0);
                ++exported;
                break;
            }
            case EntityType::Point:
            {
                writeEntityHeader(out, "POINT", info, layer);
                writePair(out, 10, info.line.x1);
                writePair(out, 20, info.line.y1);
                writePair(out, 30, 0.0);
                ++exported;
                break;
            }
            case EntityType::Circle:
            {
                writeEntityHeader(out, "CIRCLE", info, layer);
                writePair(out, 10, info.circle.cx);
                writePair(out, 20, info.circle.cy);
                writePair(out, 30, 0.0);
                writePair(out, 40, info.circle.r);
                ++exported;
                break;
            }
            case EntityType::Arc:
            {
                writeEntityHeader(out, "ARC", info, layer);
                writePair(out, 10, info.arc.cx);
                writePair(out, 20, info.arc.cy);
                writePair(out, 30, 0.0);
                writePair(out, 40, info.arc.r);
                // DXF ARC 只能表达「从 50 逆时针到 51」；顺时针弧换成同一段点集的逆时针写法，
                // 否则别的软件读到的是另一侧的补弧
                writePair(out, 50, std::min(info.arc.sa, info.arc.ea) * 180.0 / M_PI);
                writePair(out, 51, std::max(info.arc.sa, info.arc.ea) * 180.0 / M_PI);
                ++exported;
                break;
            }
            case EntityType::Ellipse:
            {
                writeEntityHeader(out, "ELLIPSE", info, layer);
                writePair(out, 10, info.ellipse.cx);
                writePair(out, 20, info.ellipse.cy);
                writePair(out, 30, 0.0);
                writePair(out, 11, info.ellipse.rx * std::cos(info.ellipse.rot));
                writePair(out, 21, info.ellipse.rx * std::sin(info.ellipse.rot));
                writePair(out, 31, 0.0);
                writePair(out, 40, info.ellipse.ry / std::max(info.ellipse.rx, 1e-9));
                ++exported;
                break;
            }
            case EntityType::Polygon:
            case EntityType::Polyline:
            {
                const IrBlobReader vertices(document.extensionBlob,
                    info.extensionDataOffset,
                    info.extensionDataSize);
                if (!vertices.valid() || info.vertexCount < 2)
                {
                    APR_WARNF("[DxfFileWriter] Entity %llu has no valid vertex data, skipped",
                        static_cast<unsigned long long>(info.sourceId));
                    break;
                }

                writeEntityHeader(out, "LWPOLYLINE", info, layer);
                writePair(out, 90, static_cast<int>(info.vertexCount));
                writePair(out, 70, info.type == EntityType::Polygon ? 1 : 0);

                const IrBlobReader bulges(document.extensionBlob, info.bulgeDataOffset, info.bulgeDataSize);
                const bool closed = info.type == EntityType::Polygon;
                for (uint32_t i = 0; i < info.vertexCount; ++i)
                {
                    double x = 0.0;
                    double y = 0.0;
                    if (!vertices.readDouble(static_cast<size_t>(i) * 2, x) ||
                        !vertices.readDouble(static_cast<size_t>(i) * 2 + 1, y))
                    {
                        break;
                    }
                    writePair(out, 10, x);
                    writePair(out, 20, y);

                    double bulge = 0.0;
                    if (bulges.valid() && (closed || i + 1 < info.vertexCount) && bulges.readDouble(i, bulge) &&
                        std::isfinite(bulge) && std::fabs(bulge) > 1e-12)
                    {
                        writePair(out, 42, bulge);
                    }
                }
                ++exported;
                break;
            }
            case EntityType::Bezier:
            {
                const double x0 = info.line.x1;
                const double y0 = info.line.y1;
                writeSampledCurve(out, info, layer, 20, false, [&](double t, double& x, double& y) {
                    const double u = 1.0 - t;
                    x = u * u * u * x0 + 3.0 * u * u * t * info.bezier.c0x + 3.0 * u * t * t * info.bezier.c1x +
                        t * t * t * info.bezier.ex;
                    y = u * u * u * y0 + 3.0 * u * u * t * info.bezier.c0y + 3.0 * u * t * t * info.bezier.c1y +
                        t * t * t * info.bezier.ey;
                });
                ++exported;
                break;
            }
            case EntityType::Bezier2:
            {
                const double x0 = info.line.x1;
                const double y0 = info.line.y1;
                writeSampledCurve(out, info, layer, 20, false, [&](double t, double& x, double& y) {
                    const double u = 1.0 - t;
                    x = u * u * x0 + 2.0 * u * t * info.bezier2.cx + t * t * info.bezier2.ex;
                    y = u * u * y0 + 2.0 * u * t * info.bezier2.cy + t * t * info.bezier2.ey;
                });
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
                std::vector<double> xs(kSegCount + 1, 0.0);
                std::vector<double> ys(kSegCount + 1, 0.0);
                bool ok = data.valid() && info.nurbsCtrlPtCount >= 2;
                for (int i = 0; ok && i <= kSegCount; ++i)
                {
                    ok = evaluateNurbs(data,
                        info.nurbsCtrlPtCount,
                        info.nurbsKnotCount,
                        info.nurbsDegree,
                        static_cast<double>(i) / kSegCount,
                        xs[static_cast<size_t>(i)],
                        ys[static_cast<size_t>(i)]);
                }
                if (!ok)
                {
                    APR_WARNF("[DxfFileWriter] NURBS %llu lacks valid control data, skipped",
                        static_cast<unsigned long long>(info.sourceId));
                    break;
                }

                writeEntityHeader(out, "LWPOLYLINE", info, layer);
                writePair(out, 90, kSegCount + 1);
                writePair(out, 70, 0);
                for (int i = 0; i <= kSegCount; ++i)
                {
                    writePair(out, 10, xs[static_cast<size_t>(i)]);
                    writePair(out, 20, ys[static_cast<size_t>(i)]);
                }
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
                    APR_WARNF("[DxfFileWriter] SmartLine %llu has no valid segment data, skipped",
                        static_cast<unsigned long long>(info.sourceId));
                    break;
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
                        writeEntityHeader(out, "LINE", info, layer);
                        writePair(out, 10, record[1]);
                        writePair(out, 20, record[2]);
                        writePair(out, 30, 0.0);
                        writePair(out, 11, record[3]);
                        writePair(out, 21, record[4]);
                        writePair(out, 31, 0.0);
                        ++exported;
                    }
                    else if (kind == SmartSegKind::Bezier2)
                    {
                        writeSampledCurve(out, info, layer, 20, false, [&](double t, double& x, double& y) {
                            const double u = 1.0 - t;
                            x = u * u * record[1] + 2.0 * u * t * record[3] + t * t * record[5];
                            y = u * u * record[2] + 2.0 * u * t * record[4] + t * t * record[6];
                        });
                        ++exported;
                    }
                    else if (kind == SmartSegKind::Bezier)
                    {
                        writeSampledCurve(out, info, layer, 20, false, [&](double t, double& x, double& y) {
                            const double u = 1.0 - t;
                            x = u * u * u * record[1] + 3.0 * u * u * t * record[3] +
                                3.0 * u * t * t * record[5] + t * t * t * record[7];
                            y = u * u * u * record[2] + 3.0 * u * u * t * record[4] +
                                3.0 * u * t * t * record[6] + t * t * t * record[8];
                        });
                        ++exported;
                    }
                }
                break;
            }
            case EntityType::Text:
            {
                // 单行 TEXT：多行内容里的换行会破坏 DXF 的「组码/值」行结构，先压平成空格。
                std::string content = info.text.text;
                for (char& ch : content)
                {
                    if (ch == '\r' || ch == '\n')
                    {
                        ch = ' ';
                    }
                }
                if (content.empty() || !std::isfinite(info.text.h) || info.text.h <= 0.0)
                {
                    break;
                }
                writeEntityHeader(out, "TEXT", info, layer);
                writePair(out, 10, info.text.x);
                writePair(out, 20, info.text.y);
                writePair(out, 30, 0.0);
                writePair(out, 40, info.text.h);
                writePair(out, 1, encodeDxfText(content));
                writePair(out, 50, info.text.a * 180.0 / M_PI);
                writePair(out, 7, "Standard");
                ++exported;
                break;
            }
            default:
                // Image / BarCode / QRCode 等当前 DXF 写出器不支持的图元：跳过
                break;
            }
        }

        writePair(out, 0, "ENDSEC");
        writePair(out, 0, "EOF");

        if (dxfEncoder().lossy())
        {
            APR_WARNF("[DxfFileWriter] Some non-ASCII characters cannot be represented in ANSI_936 (GBK) "
                      "and were replaced while writing '%s'",
                filePath);
        }

        if (exported == 0)
        {
            writeError(errorBuffer, errorBufferSize, "No supported entities to export as DXF");
            return false;
        }

        return true;
    }
}  // namespace Fio
