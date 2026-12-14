#include "FileIO/FileWriterFactory.h"
#include "FileIO/IFileWriter.h"
#include "FileIO/Writers/DxfFileWriter.h"
#include "FileIO/Writers/SvgWriter.h"
#include "FileIO/Writers/PltWriter.h"
#include "FileIO/Writers/UgWriter.h"
#if FILEIO_NATIVE
#include "FileIO/Writers/NativeWriter.h"
#endif

#include <map>
#include <string>

namespace Fio
{
    class FileWriterFactory::Impl
    {
    public:
        std::map<FileFormat, CreatorFunc> m_creators;
        std::map<FileFormat, std::string> m_formatToExt;
        bool m_initialized = false;
    };

    FileWriterFactory::FileWriterFactory()
        : m_impl(new Impl())
    {
    }

    FileWriterFactory::~FileWriterFactory()
    {
        delete m_impl;
    }

    FileWriterFactory& FileWriterFactory::instance()
    {
        static FileWriterFactory factory;
        return factory;
    }

    void FileWriterFactory::registerWriter(FileFormat format, CreatorFunc creator, const char* defaultExtension)
    {
        m_impl->m_creators[format] = creator;
        if (defaultExtension && defaultExtension[0] != '\0')
        {
            m_impl->m_formatToExt[format] = defaultExtension;
        }
    }

    IFileWriter* FileWriterFactory::createWriter(FileFormat format) const
    {
        auto it = m_impl->m_creators.find(format);
        if (it != m_impl->m_creators.end())
        {
            return it->second();
        }
        return nullptr;
    }

    void FileWriterFactory::destroyWriter(IFileWriter* writer) const
    {
        delete writer;
    }

    bool FileWriterFactory::hasWriter(FileFormat format) const
    {
        return m_impl->m_creators.find(format) != m_impl->m_creators.end();
    }

    void FileWriterFactory::forEachSupportedExtension(void (*visitor)(const char* ext, void* ctx), void* ctx) const
    {
        if (!visitor)
        {
            return;
        }
        for (const auto& pair : m_impl->m_formatToExt)
        {
            visitor(pair.second.c_str(), ctx);
        }
    }

    void FileWriterFactory::initDefaults()
    {
        // 幂等守卫：FileIOManager 每次构造都会调用本方法，
        // 单例只注册一次即可，避免重复 map 插入开销
        if (m_impl->m_initialized)
        {
            return;
        }
        m_impl->m_initialized = true;

        // DXF 格式
        registerWriter(
            FileFormat::DXF,
            []() -> IFileWriter* {
                return new DxfFileWriter();
            },
            "dxf");

        // SVG 格式
        registerWriter(
            FileFormat::SVG,
            []() -> IFileWriter* {
                return new SvgWriter();
            },
            "svg");

        // PLT/HPGL 格式
        registerWriter(
            FileFormat::PLT,
            []() -> IFileWriter* {
                return new PltWriter();
            },
            "plt");

        // UG/IGES 格式
        registerWriter(
            FileFormat::UG,
            []() -> IFileWriter* {
                return new UgWriter();
            },
            "igs");

#if FILEIO_NATIVE
        // 2D 原生格式 (.apr) —— 统一 NativeWriter，传入 FileFormat::Native
        registerWriter(
            FileFormat::Native,
            []() -> IFileWriter* {
                return new NativeWriter(FileFormat::Native);
            },
            "apr");

        // 3D 原生格式 (.apr3d) —— 统一 NativeWriter，传入 FileFormat::Native3D
        registerWriter(
            FileFormat::Native3D,
            []() -> IFileWriter* {
                return new NativeWriter(FileFormat::Native3D);
            },
            "apr3d");
#endif
    }
}  // namespace Fio