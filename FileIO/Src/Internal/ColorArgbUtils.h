#pragma once

#include "Ut/Color.h"

#include <cstdint>

namespace Fio
{
    namespace detail
    {
        // Ut::Color -> ARGB uint32（高 8 位为 alpha）
        inline uint32_t colorToArgb(const Ut::Color& c)
        {
            return (static_cast<uint32_t>(c.alpha255() & 0xFF) << 24) |
                (static_cast<uint32_t>(c.red255() & 0xFF) << 16) |
                (static_cast<uint32_t>(c.green255() & 0xFF) << 8) |
                (static_cast<uint32_t>(c.blue255() & 0xFF));
        }

        // ARGB uint32 -> Ut::Color（alpha 原样保留）
        inline Ut::Color argbToColor(uint32_t argb)
        {
            return Ut::Color::fromRGB255(
                static_cast<int>((argb >> 16) & 0xFF),
                static_cast<int>((argb >> 8) & 0xFF),
                static_cast<int>(argb & 0xFF),
                static_cast<int>((argb >> 24) & 0xFF));
        }
    }  // namespace detail
}  // namespace Fio
