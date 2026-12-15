#pragma once

#include "FileIO/IFileWriter.h"
#include "FileIO/IFileExportWriter.h"

namespace Fio
{
    /**
     * @brief UG/NX 文件写入器
     *
     * 输出 IGES 5.3 格式，Siemens NX / Unigraphics 可直接导入。
     * 输入是中立 IR（FioExportDocument），支持的图元类型：
     *   - Line → 110
     *   - Circle / Arc → 100（整圆使用起止点重合的圆弧）
     *   - Ellipse → 104
     *   - Polygon / Polyline → 106（带 bulge 时先展开为折线）
     *   - Bezier / Bezier2 / Nurbs / Spline → 126（离散为样条）
     *   - SmartLine → 逐段递归
     */
    class FILEIO_API UgWriter : public IFileWriter, public IFileExportWriter
    {
    public:
        FileFormat format() const override;
        size_t formatName(char* buffer, size_t bufferSize) const override;
        size_t defaultExtension(char* buffer, size_t bufferSize) const override;

        bool writeDocument(const char* filePath,
            const FioExportDocument& document,
            char* errorBuffer,
            size_t errorBufferSize) override;
    };
}  // namespace Fio
