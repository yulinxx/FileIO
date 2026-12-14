#include "FileIO/IFileExportWriter.h"

namespace Fio
{
    // 析构定义在 .cpp：避免 STL/虚表跨 DLL 边界内联
    IFileExportWriter::~IFileExportWriter() = default;
}  // namespace Fio
