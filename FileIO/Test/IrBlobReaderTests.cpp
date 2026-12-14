// IrBlobReader：扩展数据块的范围校验与非对齐读取。

#include <gtest/gtest.h>

#include "IrBlobReader.h"

#include <cstring>

TEST(IrBlobReaderTest, RejectsOutOfRange)
{
    const double data[] = { 1.0, 2.0 };
    Fio::BinaryBlob blob{ reinterpret_cast<uint8_t*>(const_cast<double*>(data)), sizeof(data) };
    Fio::IrBlobReader exact(blob, 8, 8);       // 8 + 8 == 16，刚好合法
    Fio::IrBlobReader outOfRange(blob, 8, 9);  // 8 + 9 > 16
    EXPECT_TRUE(exact.valid());
    EXPECT_FALSE(outOfRange.valid());
}

TEST(IrBlobReaderTest, RejectsNullBlob)
{
    Fio::BinaryBlob blob{};
    Fio::IrBlobReader reader(blob, 0, 0);
    EXPECT_FALSE(reader.valid());
}

TEST(IrBlobReaderTest, ReadsUnalignedDoubleWithoutUB)
{
    uint8_t raw[17] = {};
    const double value = 42.5;
    std::memcpy(raw + 1, &value, sizeof(value));

    Fio::BinaryBlob blob{ raw, sizeof(raw) };
    Fio::IrBlobReader reader(blob, 1, 8);
    ASSERT_TRUE(reader.valid());

    double out = 0.0;
    ASSERT_TRUE(reader.readDouble(0, out));
    EXPECT_DOUBLE_EQ(out, 42.5);

    // 越界索引必须失败，而不是越界读
    EXPECT_FALSE(reader.readDouble(1, out));
}
