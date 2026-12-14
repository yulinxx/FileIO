#include "FileIO/FileIOManager.h"

#include <cstdio>
#include <fstream>

// ----
// ---- FileIO 使用示例 ----
// 编译后执行 AprFileIOExample.exe（在当前目录生成两个小文件）
//
// 演示 FileIOManager 的基本流程：
//   格式查询 -> 写一个最小 DXF -> 导入为中立 IR -> 导出
// ----

int main()
{
    std::printf("=== AprFileIOExample ===\n");

    // ---- 1. 写一个最小 DXF（一条 LINE） ----
    const char* dxfPath = "AprFileIOExample.dxf";
    {
        std::ofstream out(dxfPath);
        out << "0\nSECTION\n2\nENTITIES\n"
            << "0\nLINE\n8\n0\n10\n0\n20\n0\n11\n100\n21\n50\n"
            << "0\nENDSEC\n0\nEOF\n";
    }

    // ---- 2. 格式查询 ----
    Fio::FileIOManager manager;
    std::printf("canImport('%s') = %d, detectFormat = %d\n",
        dxfPath, (int)manager.canImport(dxfPath), (int)manager.detectFormat(dxfPath));

    char exts[256] = {};
    const size_t needed = manager.supportedImportExtensions(exts, sizeof(exts));
    std::printf("import extensions (%zu): %s\n", needed, exts);

    // ---- 3. 导入（中立 IR）----
    // IR 是 POD，指针指向 FileIO 内部缓冲区：只在下一次同线程解析前有效，不需要也不能释放。
    // 转成 Engine 图元由上层（Main 的 FioEntityConverter）完成，FileIO 不再实例化 Engine 对象。
    char error[512] = {};
    Fio::FioParseResult ir;
    if (manager.importToIR(dxfPath, Fio::FileFormat::DXF, &ir, error, sizeof(error)))
    {
        std::printf("import ok, entities = %u, layers = %u, unit = '%s'\n",
            ir.entityCount, ir.layerCount, ir.sourceUnit);
    }
    else
    {
        std::printf("import failed: %s\n", error);
    }

    // ---- 4. 导出（IR 输入） ----
    // 这里演示空文档：writer 会明确返回失败（"No entities to export"），而不是静默写空文件。
    char exportError[512] = {};
    if (manager.exportDocument("AprFileIOExample_out.dxf", Fio::FileFormat::DXF,
            Fio::FioExportDocument{}, exportError, sizeof(exportError)))
        std::printf("export ok -> AprFileIOExample_out.dxf\n");
    else
        std::printf("export failed: %s\n", exportError);

    return 0;
}
