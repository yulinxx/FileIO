#include "FileIO/FileIOManager.h"

#include <cstdio>
#include <cstring>
#include <fstream>

// ----
// ---- FileIO 使用示例 ----
// 构建产物为 AprFileIOExample（Windows 下为 AprFileIOExample.exe），
// 在当前工作目录生成输入与输出两个 DXF 文件。
//
// 演示 FileIOManager 的完整流程：
//   格式查询 -> 写一个最小 DXF -> 导入为中立 IR -> 遍历 IR 图元
//   -> 以导入结果直接构造导出文档（round-trip）-> 导出
// ----

namespace
{
    /// 图元类型枚举的可读名称（仅示例输出用）
    const char* entityTypeName(Fio::EntityType type)
    {
        switch (type)
        {
            case Fio::EntityType::Line:     return "Line";
            case Fio::EntityType::Arc:      return "Arc";
            case Fio::EntityType::Circle:   return "Circle";
            case Fio::EntityType::Ellipse:  return "Ellipse";
            case Fio::EntityType::Polygon:  return "Polygon";
            case Fio::EntityType::Polyline: return "Polyline";
            case Fio::EntityType::Text:     return "Text";
            default:                        return "Other";
        }
    }

    /// 解析进度回调示例：真实工程中在此驱动进度条。
    /// 回调发生在解析线程上，需自行保证线程安全。
    void onParseProgress(float progress, void* ctx)
    {
        auto* printed = static_cast<int*>(ctx);
        if (*printed == 0)
        {
            std::printf("parse progress callback fired (first report: %.2f)\n", progress);
            *printed = 1;
        }
    }
}  // namespace

int main()
{
    std::printf("=== AprFileIOExample ===\n");

    // ---- 1. 写一个最小 DXF（一条 LINE、一个 CIRCLE、一个闭合 LWPOLYLINE） ----
    const char* dxfPath = "AprFileIOExample.dxf";
    {
        std::ofstream out(dxfPath);
        out << "0\nSECTION\n2\nENTITIES\n"
            // LINE：几何内联在 EntityInfo::line 中
            << "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n100\n21\n50\n"
            // CIRCLE：几何内联在 EntityInfo::circle 中
            << "0\nCIRCLE\n8\n0\n10\n50\n20\n25\n40\n10\n"
            // LWPOLYLINE：顶点不在结构体内联字段中，写入 IR 的 extensionBlob
            << "0\nLWPOLYLINE\n8\n0\n90\n3\n70\n1\n"
            << "10\n0\n20\n0\n10\n100\n20\n0\n10\n100\n20\n100\n"
            << "0\nENDSEC\n0\nEOF\n";
    }

    // ---- 2. 格式查询 ----
    Fio::FileIOManager manager;
    std::printf("canImport('%s') = %d, detectFormat = %d\n",
        dxfPath, (int)manager.canImport(dxfPath), (int)manager.detectFormat(dxfPath));

    char exts[256] = {};
    const size_t importNeeded = manager.supportedImportExtensions(exts, sizeof(exts));
    std::printf("import extensions (%zu): %s\n", importNeeded, exts);

    const size_t exportNeeded = manager.supportedExportExtensions(exts, sizeof(exts));
    std::printf("export extensions (%zu): %s\n", exportNeeded, exts);
    std::printf("canExport(DXF) = %d\n", (int)manager.canExport(Fio::FileFormat::DXF));

    // ---- 3. 导入（中立 IR）----
    // IR 是 POD，entities / layers / extensionBlob 指向 FileIO 内部缓冲区：
    // 只读、不可释放，有效期到同线程下一次解析调用为止，需立即消费。
    char error[512] = {};
    Fio::FioParseResult ir;
    int progressCtx = 0;
    if (!manager.importToIR(dxfPath, Fio::FileFormat::DXF, &ir, error, sizeof(error),
            onParseProgress, &progressCtx))
    {
        std::printf("import failed: %s\n", error);
        return 1;
    }
    std::printf("import ok, entities = %u, layers = %u, groups = %u, unit = '%s'\n",
        ir.entityCount, ir.layerCount, ir.groupCount, ir.sourceUnit);

    // ---- 4. 遍历 IR 图元 ----
    // 图层名通过 layerSourceId 关联 IrLayerInfo::sourceId 查得。
    for (uint32_t i = 0; i < ir.entityCount; ++i)
    {
        const Fio::EntityInfo& e = ir.entities[i];
        const char* layerName = "0";
        for (uint32_t li = 0; li < ir.layerCount; ++li)
        {
            if (ir.layers[li].sourceId == e.layerSourceId)
            {
                layerName = ir.layers[li].name;
                break;
            }
        }

        if (e.type == Fio::EntityType::Line)
            std::printf("  [%2u] %-8s layer='%s' line (%.1f,%.1f)-(%.1f,%.1f)\n",
                i, entityTypeName(e.type), layerName, e.line.x1, e.line.y1, e.line.x2, e.line.y2);
        else if (e.type == Fio::EntityType::Circle)
            std::printf("  [%2u] %-8s layer='%s' circle c=(%.1f,%.1f) r=%.1f\n",
                i, entityTypeName(e.type), layerName, e.circle.cx, e.circle.cy, e.circle.r);
        else if (e.type == Fio::EntityType::Polyline || e.type == Fio::EntityType::Polygon)
        {
            // 复杂几何（顶点序列）在 extensionBlob 中：读取前必须校验偏移与长度，
            // 不可信任 IR 内的 offset/size —— 畸形文件可能给出越界值。
            std::printf("  [%2u] %-8s layer='%s' %u vertices",
                i, entityTypeName(e.type), layerName, e.vertexCount);
            const size_t need = static_cast<size_t>(e.extensionDataOffset) + e.extensionDataSize;
            if (need > ir.extensionBlob.size)
            {
                std::printf("  [skipped: extension blob out of range]\n");
                continue;
            }
            const double* verts = reinterpret_cast<const double*>(ir.extensionBlob.data + e.extensionDataOffset);
            for (uint32_t v = 0; v + 1 < e.vertexCount * 2; v += 2)
                std::printf(" (%.0f,%.0f)", verts[v], verts[v + 1]);
            std::printf("\n");
        }
        else
            std::printf("  [%2u] %-8s layer='%s'\n", i, entityTypeName(e.type), layerName);
    }

    // ---- 5. 导出（IR 输入，round-trip） ----
    // 导出文档是借用视图：直接引用第 3 步导入结果的数组与扩展块，
    // 调用期间必须保持有效。此处 IR 仍在本线程有效期内，可直接写出。
    Fio::FioExportDocument doc;
    doc.entities = ir.entities;
    doc.entityCount = ir.entityCount;
    doc.layers = ir.layers;
    doc.layerCount = ir.layerCount;
    doc.groups = ir.groups;
    doc.groupCount = ir.groupCount;
    doc.extensionBlob = ir.extensionBlob;

    char exportError[512] = {};
    if (manager.exportDocument("AprFileIOExample_out.dxf", Fio::FileFormat::DXF,
            doc, exportError, sizeof(exportError)))
        std::printf("export ok -> AprFileIOExample_out.dxf\n");
    else
        std::printf("export failed: %s\n", exportError);

    // ---- 6. 空文档导出 ----
    // 演示失败路径：writer 会明确返回失败（"No entities to export"），而不是静默写空文件。
    Fio::FioExportDocument emptyDoc;
    if (manager.exportDocument("AprFileIOExample_empty.dxf", Fio::FileFormat::DXF,
            emptyDoc, exportError, sizeof(exportError)))
        std::printf("export ok -> AprFileIOExample_empty.dxf\n");
    else
        std::printf("empty export rejected: %s\n", exportError);

    return 0;
}
