#pragma once

// ---- IrGeometrySampling：writer 共用的曲线采样 ----
//
// 只依赖标准库，不依赖 Utility / Engine：
//   - 二次 / 三次贝塞尔按固定段数采样；
//   - DXF bulge（tan(θ/4)）按圆弧采样成折线，供 HPGL / IGES 这类只吃折线的格式使用。
//
// SVG 需要保留圆弧命令，不使用 bulge 采样，但复用贝塞尔采样。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace Fio
{
    constexpr double kIrPi = 3.14159265358979323846;

    struct IrPoint2D
    {
        double x{ 0.0 };
        double y{ 0.0 };
    };

    inline std::vector<IrPoint2D> sampleQuadratic(const IrPoint2D& p0, const IrPoint2D& c, const IrPoint2D& p1,
        int segments)
    {
        std::vector<IrPoint2D> points;
        points.reserve(static_cast<size_t>(segments) + 1);
        for (int i = 0; i <= segments; ++i)
        {
            const double t = static_cast<double>(i) / segments;
            const double u = 1.0 - t;
            points.push_back(IrPoint2D{ u * u * p0.x + 2.0 * u * t * c.x + t * t * p1.x,
                u * u * p0.y + 2.0 * u * t * c.y + t * t * p1.y });
        }
        return points;
    }

    inline std::vector<IrPoint2D> sampleCubic(const IrPoint2D& p0, const IrPoint2D& c0, const IrPoint2D& c1,
        const IrPoint2D& p1, int segments)
    {
        std::vector<IrPoint2D> points;
        points.reserve(static_cast<size_t>(segments) + 1);
        for (int i = 0; i <= segments; ++i)
        {
            const double t = static_cast<double>(i) / segments;
            const double u = 1.0 - t;
            points.push_back(IrPoint2D{ u * u * u * p0.x + 3.0 * u * u * t * c0.x + 3.0 * u * t * t * c1.x + t * t * t * p1.x,
                u * u * u * p0.y + 3.0 * u * u * t * c0.y + 3.0 * u * t * t * c1.y + t * t * t * p1.y });
        }
        return points;
    }

    /// 把一段 bulge 圆弧追加到折线（不含起点，含终点）。bulge 非法时退化为直线。
    inline void appendBulgePolyline(std::vector<IrPoint2D>& out, const IrPoint2D& p0, const IrPoint2D& p1,
        double bulge)
    {
        if (!std::isfinite(bulge) || std::fabs(bulge) < 1e-12)
        {
            out.push_back(p1);
            return;
        }

        const double theta = 4.0 * std::atan(bulge);
        const double dx = p1.x - p0.x;
        const double dy = p1.y - p0.y;
        const double chord = std::sqrt(dx * dx + dy * dy);
        if (!(chord > 0.0) || !std::isfinite(theta) || std::fabs(std::sin(theta / 2.0)) < 1e-12)
        {
            out.push_back(p1);
            return;
        }

        const double radius = chord / (2.0 * std::sin(std::fabs(theta) / 2.0));
        // 圆心：弦中点沿左法线偏移 (chord/2)/tan(θ/2)（带符号，θ<0 时在右侧）
        const double offset = (chord / 2.0) / std::tan(theta / 2.0);
        const double nx = -dy / chord;
        const double ny = dx / chord;
        const double cx = (p0.x + p1.x) * 0.5 + nx * offset;
        const double cy = (p0.y + p1.y) * 0.5 + ny * offset;

        const double startAngle = std::atan2(p0.y - cy, p0.x - cx);
        const int steps = std::max(2, static_cast<int>(std::ceil(std::fabs(theta) / (kIrPi / 16.0))));
        for (int i = 1; i <= steps; ++i)
        {
            const double angle = startAngle + theta * static_cast<double>(i) / steps;
            out.push_back(IrPoint2D{ cx + radius * std::cos(angle), cy + radius * std::sin(angle) });
        }
    }
}  // namespace Fio
