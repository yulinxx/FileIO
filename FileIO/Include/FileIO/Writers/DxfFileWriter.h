#pragma once

#include "FileIO/IFileWriter.h"
#include "FileIO/IFileExportWriter.h"

namespace Fio
{
    class FILEIO_API DxfFileWriter : public IFileWriter, public IFileExportWriter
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
