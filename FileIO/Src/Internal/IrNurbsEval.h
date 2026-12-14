#pragma once

// ---- IrNurbsEval：中立 IR 的 NURBS 求值 ----
//
// IR 的 NURBS 扩展块布局：[控制点(n*2 doubles)][节点(k doubles)][权重(n doubles)]。
// 外部格式 writer（DXF/SVG/PLT/IGES）都需要采样曲线，所以集中在这里，避免四份拷贝。
// 只依赖 IrBlobReader，不依赖任何 Engine 类型。

#include "IrBlobReader.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Fio
{
    namespace detail
    {
        inline int nurbsFindSpan(int degree, int ctrlCount, const std::vector<double>& knots, double t)
        {
            const int n = ctrlCount - 1;
            if (t >= knots[static_cast<size_t>(n) + 1])
            {
                return n;
            }
            if (t <= knots[static_cast<size_t>(degree)])
            {
                return degree;
            }
            int low = degree;
            int high = n + 1;
            int mid = (low + high) / 2;
            while (t < knots[static_cast<size_t>(mid)] || t >= knots[static_cast<size_t>(mid) + 1])
            {
                if (t < knots[static_cast<size_t>(mid)])
                {
                    high = mid;
                }
                else
                {
                    low = mid;
                }
                mid = (low + high) / 2;
            }
            return mid;
        }

        inline void nurbsBasis(int span, double t, int degree, const std::vector<double>& knots, std::vector<double>& out)
        {
            out.assign(static_cast<size_t>(degree) + 1, 0.0);
            std::vector<double> left(static_cast<size_t>(degree) + 1, 0.0);
            std::vector<double> right(static_cast<size_t>(degree) + 1, 0.0);
            out[0] = 1.0;
            for (int j = 1; j <= degree; ++j)
            {
                left[static_cast<size_t>(j)] = t - knots[static_cast<size_t>(span) + 1 - static_cast<size_t>(j)];
                right[static_cast<size_t>(j)] = knots[static_cast<size_t>(span) + static_cast<size_t>(j)] - t;
                double saved = 0.0;
                for (int r = 0; r < j; ++r)
                {
                    const double denom = right[static_cast<size_t>(r) + 1] + left[static_cast<size_t>(j - r)];
                    const double temp = (denom != 0.0) ? out[static_cast<size_t>(r)] / denom : 0.0;
                    out[static_cast<size_t>(r)] = saved + right[static_cast<size_t>(r) + 1] * temp;
                    saved = left[static_cast<size_t>(j - r)] * temp;
                }
                out[static_cast<size_t>(j)] = saved;
            }
        }
    }  // namespace detail

    /// 求 NURBS 上一点（参数 t ∈ [0,1]）。节点或控制点不足时返回 false。
    inline bool evaluateNurbsCurve(const IrBlobReader& data,
        uint32_t ctrlCount,
        uint32_t knotCount,
        int degree,
        double t,
        double& outX,
        double& outY)
    {
        if (ctrlCount < 2 || degree < 1 || knotCount < ctrlCount + static_cast<uint32_t>(degree) + 1)
        {
            return false;
        }

        std::vector<double> ctrl(static_cast<size_t>(ctrlCount) * 2, 0.0);
        for (size_t i = 0; i < ctrl.size(); ++i)
        {
            if (!data.readDouble(i, ctrl[i]))
            {
                return false;
            }
        }

        std::vector<double> knots(knotCount, 0.0);
        for (size_t i = 0; i < knots.size(); ++i)
        {
            if (!data.readDouble(ctrl.size() + i, knots[i]))
            {
                return false;
            }
        }

        std::vector<double> weights(ctrlCount, 1.0);
        for (size_t i = 0; i < weights.size(); ++i)
        {
            double w = 1.0;
            if (!data.readDouble(ctrl.size() + knots.size() + i, w))
            {
                break;
            }
            weights[i] = (w > 0.0) ? w : 1.0;
        }

        const int n = static_cast<int>(ctrlCount) - 1;
        const double tMin = knots[static_cast<size_t>(degree)];
        const double tMax = knots[static_cast<size_t>(n) + 1];
        if (!(tMax > tMin))
        {
            return false;
        }
        const double u = tMin + std::clamp(t, 0.0, 1.0) * (tMax - tMin - 1e-12);
        const int span = detail::nurbsFindSpan(degree, static_cast<int>(ctrlCount), knots, u);

        std::vector<double> basis;
        detail::nurbsBasis(span, u, degree, knots, basis);

        double sumWeight = 0.0;
        double sumX = 0.0;
        double sumY = 0.0;
        for (int j = 0; j <= degree; ++j)
        {
            const int index = span - degree + j;
            if (index < 0 || index > n)
            {
                continue;
            }
            const double w = weights[static_cast<size_t>(index)] * basis[static_cast<size_t>(j)];
            sumWeight += w;
            sumX += w * ctrl[static_cast<size_t>(index) * 2];
            sumY += w * ctrl[static_cast<size_t>(index) * 2 + 1];
        }
        if (sumWeight == 0.0)
        {
            return false;
        }
        outX = sumX / sumWeight;
        outY = sumY / sumWeight;
        return true;
    }
}  // namespace Fio
