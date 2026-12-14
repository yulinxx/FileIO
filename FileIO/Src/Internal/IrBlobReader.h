#pragma once

// ---- IrBlobReader：[FioExportDocument/FioParseResult] 扩展数据块的只读视图 ----
//
// IR 的数字数组统一放在 extensionBlob 里，用 offset + size 引用。这个视图负责：
//   1. 在构造时做一次范围校验（offset + size <= blob.size，size_t 相加防溢出）；
//   2. 所有读取走 memcpy，不假设 blob 内部的指针对齐（畸形文件 + 拼接后的 blob
//      都可能给出非 8 字节对齐的偏移）。
//
// 只读、不拥有内存；blob 必须活到本对象使用结束。

#include "FileIO/FioTypes.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace Fio
{
    class IrBlobReader
    {
    public:
        IrBlobReader(const BinaryBlob& blob, uint32_t offset, uint32_t size)
            : m_data(nullptr)
            , m_size(0)
        {
            const size_t end = static_cast<size_t>(offset) + static_cast<size_t>(size);
            if (blob.data != nullptr && end <= blob.size)
            {
                m_data = blob.data + offset;
                m_size = size;
            }
        }

        bool valid() const
        {
            return m_data != nullptr;
        }

        size_t byteSize() const
        {
            return m_size;
        }

        size_t doubleCount() const
        {
            return m_size / sizeof(double);
        }

        bool readDouble(size_t index, double& out) const
        {
            const size_t byteOffset = index * sizeof(double);
            if (m_data == nullptr || byteOffset + sizeof(double) > m_size)
            {
                return false;
            }
            std::memcpy(&out, m_data + byteOffset, sizeof(double));
            return true;
        }

        bool readFloats(size_t byteOffset, size_t floatCount, float* out) const
        {
            if (m_data == nullptr || out == nullptr)
            {
                return false;
            }
            if (byteOffset + floatCount * sizeof(float) > m_size)
            {
                return false;
            }
            std::memcpy(out, m_data + byteOffset, floatCount * sizeof(float));
            return true;
        }

    private:
        const uint8_t* m_data;
        size_t m_size;
    };
}  // namespace Fio
