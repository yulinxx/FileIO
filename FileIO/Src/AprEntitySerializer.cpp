#include "AprEntitySerializer.h"

#include "Engine2D/AprEntity/AprArc.h"
#include "Engine2D/AprEntity/AprBarCode.h"
#include "Engine2D/AprEntity/AprBezier.h"
#include "Engine2D/AprEntity/AprBezier2.h"
#include "Engine2D/AprEntity/AprCircle.h"
#include "Engine2D/AprEntity/AprEllipse.h"
#include "Engine2D/AprEntity/AprImage.h"
#include "Engine2D/AprEntity/AprLine.h"
#include "Engine2D/AprEntity/AprNurbs.h"
#include "Engine2D/AprEntity/AprPoint.h"
#include "Engine2D/AprEntity/AprPolygon.h"
#include "Engine2D/AprEntity/AprQRCode.h"
#include "Engine2D/AprEntity/AprSmartLine.h"
#include "Engine2D/AprEntity/AprPath.h"
#include "Engine2D/AprEntity/AprText.h"
#include "Engine3D/AprEntity/AprMeshEntity.h"
#include "Engine/Layer/AprLayer.h"
#include "Engine/AprEntity/AprEntity.h"
#include "Engine2D/AprEntity/AprFillRegion.h"
#include "Log/AprLogger.h"
#include "Ut/Color.h"
#include "ColorArgbUtils.h"

namespace Fio
{
    namespace
    {
        struct EntityTypeMapping
        {
            Eg::EType engineType;
            apr::proto::EntityType protoType;
        };

        // 单一事实源：新增图元时只补这一张表，避免 to/from 两处 switch 漂移（C1）。
        constexpr EntityTypeMapping kEntityTypeMappings[] = {
            {Eg::EType::POINT,       apr::proto::ENTITY_POINT},
            {Eg::EType::LINE,        apr::proto::ENTITY_LINE},
            {Eg::EType::POLYGON,     apr::proto::ENTITY_POLYGON},
            {Eg::EType::ARC,         apr::proto::ENTITY_ARC},
            {Eg::EType::CIRCLE,      apr::proto::ENTITY_CIRCLE},
            {Eg::EType::ELLIPSE,     apr::proto::ENTITY_ELLIPSE},
            {Eg::EType::BEZIER2,     apr::proto::ENTITY_BEZIER2},
            {Eg::EType::BEZIER,      apr::proto::ENTITY_BEZIER},
            {Eg::EType::SPLINE,      apr::proto::ENTITY_SPLINE},
            {Eg::EType::SMARTLINE,   apr::proto::ENTITY_SMARTLINE},
            {Eg::EType::PATH,        apr::proto::ENTITY_PATH},
            {Eg::EType::TEXT,        apr::proto::ENTITY_TEXT},
            {Eg::EType::BAR_CODE,    apr::proto::ENTITY_BAR_CODE},
            {Eg::EType::QR_CODE,     apr::proto::ENTITY_QR_CODE},
            {Eg::EType::IMAGE,       apr::proto::ENTITY_IMAGE},
            {Eg::EType::MESH,        apr::proto::ENTITY_MESH},
            {Eg::EType::GROUP,       apr::proto::ENTITY_GROUP},
            {Eg::EType::FILL_REGION, apr::proto::ENTITY_FILL_REGION},
        };

        apr::proto::EntityType toProtoType(Eg::EType type)
        {
            for (const auto& m : kEntityTypeMappings)
            {
                if (m.engineType == type)
                {
                    return m.protoType;
                }
            }
            return apr::proto::ENTITY_UNKNOWN;
        }

        Eg::EType fromProtoType(apr::proto::EntityType type)
        {
            for (const auto& m : kEntityTypeMappings)
            {
                if (m.protoType == type)
                {
                    return m.engineType;
                }
            }
            return Eg::EType::UNKNOWN;
        }

        void toProtoVec2(const Ut::Vec2d& v, apr::proto::Vec2d* p)
        {
            p->set_x(v.x());
            p->set_y(v.y());
        }

        Ut::Vec2d fromProtoVec2(const apr::proto::Vec2d& p)
        {
            return Ut::Vec2d(p.x(), p.y());
        }

        void toProtoVec3(const Ut::Vec3f& v, apr::proto::Vec3fData* p)
        {
            p->set_x(v[0]);
            p->set_y(v[1]);
            p->set_z(v[2]);
        }

        Ut::Vec3f fromProtoVec3(const apr::proto::Vec3fData& p)
        {
            return Ut::Vec3f(p.x(), p.y(), p.z());
        }

        // SMARTLINE 的段本身也可能是 SMARTLINE（嵌套复合曲线），文件里因此可能出现
        // 任意深度的递归结构。读写都设上限，避免恶意或损坏文件在递归时耗尽调用栈。
        constexpr int kMaxEntityNestingDepth = 32;
        thread_local int t_entityNestingDepth = 0;

        /// 递归深度守卫：构造时 +1，析构时 -1
        struct EntityNestingGuard
        {
            EntityNestingGuard() { ++t_entityNestingDepth; }
            ~EntityNestingGuard() { --t_entityNestingDepth; }
        };

        bool entityNestingTooDeep()
        {
            return t_entityNestingDepth > kMaxEntityNestingDepth;
        }

        // 颜色的 ARGB 编解码放在 Internal/ColorArgbUtils.h 中统一提供：
        // unity build 会把多个 cpp 合并进同一翻译单元，各写一份会重复定义。
    }  // namespace



    using SerializePayloadFn = void (*)(const Eg::AprEntity&, apr::proto::EntityData*);
    struct SerializePayloadEntry { Eg::EType type; SerializePayloadFn fn; };

    // Payload 分发表（C1 第二步）：新增类型只需加 handler + 一行表项。
    void ser_point(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
out->mutable_point_data();
    }

    void ser_line(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* line = static_cast<const Eg::AprLine*>(&entity);
            auto* data = out->mutable_line_data();
            const auto& pts = line->pointRef();
            data->mutable_points()->Reserve(static_cast<int>(pts.size()));
            for (const auto& pt : pts)
            {
                toProtoVec2(pt, data->add_points());
            }
        }
    }

    void ser_polygon(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* poly = static_cast<const Eg::AprPolygon*>(&entity);
            auto* data = out->mutable_polygon_data();
            const auto& verts = poly->vertices();
            data->mutable_vertices()->Reserve(static_cast<int>(verts.size()));
            for (const auto& v : verts)
            {
                toProtoVec2(v, data->add_vertices());
            }
            data->set_sides(poly->nSides);
            data->set_circum_radius(poly->dCircumRadius);
            if (poly->hasBulges())
            {
                const auto& bulges = poly->bulges();
                data->mutable_bulges()->Reserve(static_cast<int>(bulges.size()));
                for (double bulge : bulges)
                {
                    data->add_bulges(bulge);
                }
            }
        }
    }

    void ser_arc(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* arc = static_cast<const Eg::AprArc*>(&entity);
            auto* data = out->mutable_arc_data();
            data->set_radius(arc->dRadius);
            data->set_start_angle(arc->dStartAngle);
            data->set_end_angle(arc->dEndAngle);
        }
    }

    void ser_circle(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* circle = static_cast<const Eg::AprCircle*>(&entity);
            out->mutable_circle_data()->set_radius(circle->dRadius);
        }
    }

    void ser_ellipse(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* ell = static_cast<const Eg::AprEllipse*>(&entity);
            auto* data = out->mutable_ellipse_data();
            data->set_radius_x(ell->dRadiusX);
            data->set_radius_y(ell->dRadiusY);
            data->set_rotation(ell->dRotation);
        }
    }

    void ser_bezier2(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* bz = static_cast<const Eg::AprBezier2*>(&entity);
            auto* data = out->mutable_bezier2_data();
            toProtoVec2(bz->ptCtrl, data->mutable_ctrl());
            toProtoVec2(bz->ptEnd, data->mutable_end());
        }
    }

    void ser_bezier(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* bz = static_cast<const Eg::AprBezier*>(&entity);
            auto* data = out->mutable_bezier_data();
            toProtoVec2(bz->ptCtrl0, data->mutable_ctrl0());
            toProtoVec2(bz->ptCtrl1, data->mutable_ctrl1());
            toProtoVec2(bz->ptEnd, data->mutable_end());
        }
    }

    void ser_spline(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* spl = static_cast<const Eg::AprNurbs*>(&entity);
            auto* data = out->mutable_spline_data();
            data->set_degree(spl->nDegree);
            data->mutable_knots()->Reserve(static_cast<int>(spl->knotRef().size()));
            data->mutable_weights()->Reserve(static_cast<int>(spl->weightRef().size()));
            data->mutable_control_points()->Reserve(static_cast<int>(spl->controlPointRef().size()));
            for (double k : spl->knotRef())
            {
                data->add_knots(k);
            }
            for (double w : spl->weightRef())
            {
                data->add_weights(w);
            }
            for (const auto& cp : spl->controlPointRef())
            {
                toProtoVec2(cp, data->add_control_points());
            }
        }
    }

    void ser_smartline(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            // 复合曲线：逐段递归序列化。段坐标独立保存，
            // 读取时不会按“连接上一段”重新平移。
            const auto* smart = static_cast<const Eg::AprSmartLine*>(&entity);
            auto* data = out->mutable_smartline_data();
            data->mutable_segments()->Reserve(static_cast<int>(smart->segmentCount()));
            for (size_t i = 0; i < smart->segmentCount(); ++i)
            {
                const Eg::AprEntity* segment = smart->segment(i);
                if (segment)
                {
                    AprEntitySerializer::serializeEntity(*segment, data->add_segments());
                }
            }
        }
    }

    void ser_path(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* path = static_cast<const Eg::AprPath*>(&entity);
            auto* data = out->mutable_path_data();
            data->mutable_segments()->Reserve(static_cast<int>(path->segmentCount()));
            for (const auto& seg : path->segments())
            {
                auto* s = data->add_segments();
                switch (seg.kind)
                {
                case Eg::AprPathSegKind::Line:   s->set_kind(apr::proto::PATH_SEG_LINE); break;
                case Eg::AprPathSegKind::Cubic:  s->set_kind(apr::proto::PATH_SEG_CUBIC); break;
                case Eg::AprPathSegKind::Quad:   s->set_kind(apr::proto::PATH_SEG_QUAD); break;
                case Eg::AprPathSegKind::Arc:    s->set_kind(apr::proto::PATH_SEG_ARC); break;
                }
                toProtoVec2(seg.end, s->mutable_end());
                toProtoVec2(seg.c1, s->mutable_c1());
                toProtoVec2(seg.c2, s->mutable_c2());
                toProtoVec2(seg.arcCenter, s->mutable_arc_center());
                s->set_arc_radius(seg.arcRadius);
                s->set_arc_start_angle(seg.arcStartAngle);
                s->set_arc_end_angle(seg.arcEndAngle);
                s->set_arc_ccw(seg.arcCCW);
            }
        }
    }

    void ser_text(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* txt = static_cast<const Eg::AprText*>(&entity);
            auto* data = out->mutable_text_data();
            data->set_font_name(txt->fontName());
            data->set_height(txt->dHeight);
            data->set_rotation(txt->dRotation);
            data->set_h_align(static_cast<int32_t>(txt->hAlign));
            data->set_v_align(static_cast<int32_t>(txt->vAlign));
            data->set_bold(txt->bBold);
            data->set_italic(txt->bItalic);
            data->set_text(txt->text());
        }
    }

    void ser_bar_code(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* bc = static_cast<const Eg::AprBarCode*>(&entity);
            auto* data = out->mutable_barcode_data();
            data->set_data(bc->data());
            data->set_width(bc->dWidth);
            data->set_height(bc->dHeight);
        }
    }

    void ser_qr_code(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* qr = static_cast<const Eg::AprQRCode*>(&entity);
            auto* data = out->mutable_qrcode_data();
            data->set_data(qr->data());
            data->set_module_size(qr->dModuleSize);
            data->set_ecc(static_cast<int32_t>(qr->ecc()));
            data->set_border_size(qr->borderSize());
        }
    }

    void ser_image(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            const auto* img = static_cast<const Eg::AprImage*>(&entity);
            auto* data = out->mutable_image_data();
            data->set_width(img->nWidth);
            data->set_height(img->nHeight);
            data->set_pixel_format(static_cast<int32_t>(img->ePixelFormat));
            // 优化: 使用 string_view 风格设置像素数据，避免额外复制
            // protobuf-lite 的 set_pixel_data(const char*, size_t) 直接使用指针+长度
            if (img->pixelData() && img->pixelDataSize() > 0)
            {
                data->set_pixel_data(reinterpret_cast<const char*>(img->pixelData()), img->pixelDataSize());
            }
            toProtoVec2(img->topLeft, data->mutable_top_left());
            toProtoVec2(img->topRight, data->mutable_top_right());
            toProtoVec2(img->bottomLeft, data->mutable_bottom_left());
            toProtoVec2(img->bottomRight, data->mutable_bottom_right());
        }
    }

    void ser_fill_region(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            // 跨 DLL 只使用 POD 访问器读取三角形顶点流与来源 ID
            const auto* fill = static_cast<const Eg::AprFillRegion*>(&entity);
            auto* data = out->mutable_fill_region_data();
            const size_t vertexCount = fill->vertexCount();
            data->mutable_vertices()->Reserve(static_cast<int>(vertexCount));
            for (size_t i = 0; i < vertexCount; ++i)
            {
                toProtoVec2(fill->vertices()[i], data->add_vertices());
            }
            const size_t sourceCount = fill->sourceCount();
            data->mutable_source_ids()->Reserve(static_cast<int>(sourceCount));
            for (size_t i = 0; i < sourceCount; ++i)
            {
                data->add_source_ids(static_cast<uint64_t>(fill->sources()[i]));
            }
        }
    }

    void ser_mesh(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
{
            // 3D 网格图元序列化：顶点、法线、材质属性
            const auto* mesh = static_cast<const Eg::AprMeshEntity*>(&entity);
            auto* data = out->mutable_mesh_data();

            data->mutable_vertices()->Reserve(static_cast<int>(mesh->vertices.size()));
            data->mutable_normals()->Reserve(static_cast<int>(mesh->normals.size()));

            // 顶点数据
            for (const auto& v : mesh->vertices)
            {
                toProtoVec3(v, data->add_vertices());
            }

            // 法线数据
            for (const auto& n : mesh->normals)
            {
                toProtoVec3(n, data->add_normals());
            }

            // 材质属性
            data->set_ambient_r(mesh->ambientColor[0]);
            data->set_ambient_g(mesh->ambientColor[1]);
            data->set_ambient_b(mesh->ambientColor[2]);
            data->set_diffuse_r(mesh->diffuseColor[0]);
            data->set_diffuse_g(mesh->diffuseColor[1]);
            data->set_diffuse_b(mesh->diffuseColor[2]);
            data->set_specular_r(mesh->specularColor[0]);
            data->set_specular_g(mesh->specularColor[1]);
            data->set_specular_b(mesh->specularColor[2]);
            data->set_shininess(mesh->shininess);
        }
    }

    const SerializePayloadEntry kSerializePayloadTable[] = {
        {Eg::EType::POINT, &ser_point},
        {Eg::EType::LINE, &ser_line},
        {Eg::EType::POLYGON, &ser_polygon},
        {Eg::EType::ARC, &ser_arc},
        {Eg::EType::CIRCLE, &ser_circle},
        {Eg::EType::ELLIPSE, &ser_ellipse},
        {Eg::EType::BEZIER2, &ser_bezier2},
        {Eg::EType::BEZIER, &ser_bezier},
        {Eg::EType::SPLINE, &ser_spline},
        {Eg::EType::SMARTLINE, &ser_smartline},
        {Eg::EType::PATH, &ser_path},
        {Eg::EType::TEXT, &ser_text},
        {Eg::EType::BAR_CODE, &ser_bar_code},
        {Eg::EType::QR_CODE, &ser_qr_code},
        {Eg::EType::IMAGE, &ser_image},
        {Eg::EType::FILL_REGION, &ser_fill_region},
        {Eg::EType::MESH, &ser_mesh},
    };

    void serializeEntityPayload(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
        for (const auto& entry : kSerializePayloadTable)
        {
            if (entry.type == entity.eType)
            {
                entry.fn(entity, out);
                return;
            }
        }
    }

    using DeserializePayloadFn = std::unique_ptr<Eg::AprEntity> (*)(const apr::proto::EntityData&);
    struct DeserializePayloadEntry { Eg::EType type; DeserializePayloadFn fn; };

    std::unique_ptr<Eg::AprEntity> des_point(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
result = std::make_unique<Eg::AprPoint>();
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_line(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto line = std::make_unique<Eg::AprLine>();
            if (protoEntity.has_line_data())
            {
                const auto& ld = protoEntity.line_data();
                const int pointCount = ld.points_size();
                if (pointCount > 0)
                {
                    line->reservePoints(static_cast<size_t>(pointCount));
                    for (int j = 0; j < pointCount; ++j)
                    {
                        line->addPoint(fromProtoVec2(ld.points(j)));
                    }
                }
            }
            result = std::move(line);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_polygon(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto poly = std::make_unique<Eg::AprPolygon>();
            if (protoEntity.has_polygon_data())
            {
                const auto& pd = protoEntity.polygon_data();
                auto& verts = poly->verticesMutable();
                const int vertCount = pd.vertices_size();
                if (vertCount > 0)
                {
                    verts.reserve(static_cast<size_t>(vertCount));
                    for (int j = 0; j < vertCount; ++j)
                    {
                        verts.push_back(fromProtoVec2(pd.vertices(j)));
                    }
                }
                poly->nSides = pd.sides();
                poly->dCircumRadius = pd.circum_radius();
                if (pd.bulges_size() > 0)
                {
                    // verticesMutable() 会清空 bulge，必须在顶点写完之后再挂圆弧参数。
                    std::vector<double> bulges(pd.bulges().begin(), pd.bulges().end());
                    poly->setBulges(std::move(bulges));
                }
            }
            result = std::move(poly);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_arc(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto arc = std::make_unique<Eg::AprArc>();
            if (protoEntity.has_arc_data())
            {
                arc->dRadius = protoEntity.arc_data().radius();
                arc->dStartAngle = protoEntity.arc_data().start_angle();
                arc->dEndAngle = protoEntity.arc_data().end_angle();
            }
            result = std::move(arc);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_circle(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto circle = std::make_unique<Eg::AprCircle>();
            if (protoEntity.has_circle_data())
            {
                circle->dRadius = protoEntity.circle_data().radius();
            }
            result = std::move(circle);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_ellipse(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto ell = std::make_unique<Eg::AprEllipse>();
            if (protoEntity.has_ellipse_data())
            {
                ell->dRadiusX = protoEntity.ellipse_data().radius_x();
                ell->dRadiusY = protoEntity.ellipse_data().radius_y();
                ell->dRotation = protoEntity.ellipse_data().rotation();
            }
            result = std::move(ell);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_bezier2(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto bz = std::make_unique<Eg::AprBezier2>();
            if (protoEntity.has_bezier2_data())
            {
                bz->ptCtrl = fromProtoVec2(protoEntity.bezier2_data().ctrl());
                bz->ptEnd = fromProtoVec2(protoEntity.bezier2_data().end());
            }
            result = std::move(bz);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_bezier(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto bz = std::make_unique<Eg::AprBezier>();
            if (protoEntity.has_bezier_data())
            {
                bz->ptCtrl0 = fromProtoVec2(protoEntity.bezier_data().ctrl0());
                bz->ptCtrl1 = fromProtoVec2(protoEntity.bezier_data().ctrl1());
                bz->ptEnd = fromProtoVec2(protoEntity.bezier_data().end());
            }
            result = std::move(bz);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_spline(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto spl = std::make_unique<Eg::AprNurbs>();
            if (protoEntity.has_spline_data())
            {
                const auto& sd = protoEntity.spline_data();
                spl->nDegree = sd.degree();

                const int knotCount = sd.knots_size();
                const int weightCount = sd.weights_size();
                const int cpCount = sd.control_points_size();

                if (knotCount > 0)
                {
                    spl->reserveKnots(static_cast<size_t>(knotCount));
                    for (int j = 0; j < knotCount; ++j)
                    {
                        spl->addKnot(sd.knots(j));
                    }
                }
                if (weightCount > 0)
                {
                    spl->reserveWeights(static_cast<size_t>(weightCount));
                    for (int j = 0; j < weightCount; ++j)
                    {
                        spl->addWeight(sd.weights(j));
                    }
                }
                if (cpCount > 0)
                {
                    spl->reserveControlPoints(static_cast<size_t>(cpCount));
                    for (int j = 0; j < cpCount; ++j)
                    {
                        spl->addControlPoint(fromProtoVec2(sd.control_points(j)));
                    }
                }
            }
            result = std::move(spl);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_smartline(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto smart = std::make_unique<Eg::AprSmartLine>();
            if (protoEntity.has_smartline_data())
            {
                const auto& sd = protoEntity.smartline_data();
                for (int j = 0; j < sd.segments_size(); ++j)
                {
                    auto segment = AprEntitySerializer::deserializeEntity(sd.segments(j));
                    if (segment)
                    {
                        // connectToPrevious=false：段坐标已随文件独立保存，
                        // 若按“连接上一段”追加会把后段再次平移到前段终点。
                        smart->addSegmentUnique(std::move(segment), false);
                    }
                }
            }
            result = std::move(smart);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_path(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto path = std::make_unique<Eg::AprPath>();
            if (protoEntity.has_path_data())
            {
                const auto& pd = protoEntity.path_data();
                std::vector<Eg::AprPathSeg> segs;
                segs.reserve(static_cast<size_t>(pd.segments_size()));
                for (int j = 0; j < pd.segments_size(); ++j)
                {
                    const auto& s = pd.segments(j);
                    Eg::AprPathSeg seg;
                    switch (s.kind())
                    {
                    case apr::proto::PATH_SEG_LINE:  seg.kind = Eg::AprPathSegKind::Line;  break;
                    case apr::proto::PATH_SEG_CUBIC: seg.kind = Eg::AprPathSegKind::Cubic; break;
                    case apr::proto::PATH_SEG_QUAD:  seg.kind = Eg::AprPathSegKind::Quad;  break;
                    case apr::proto::PATH_SEG_ARC:   seg.kind = Eg::AprPathSegKind::Arc;   break;
                    default: seg.kind = Eg::AprPathSegKind::Line; break;
                    }
                    seg.end = fromProtoVec2(s.end());
                    seg.c1 = fromProtoVec2(s.c1());
                    seg.c2 = fromProtoVec2(s.c2());
                    seg.arcCenter = fromProtoVec2(s.arc_center());
                    seg.arcRadius = s.arc_radius();
                    seg.arcStartAngle = s.arc_start_angle();
                    seg.arcEndAngle = s.arc_end_angle();
                    seg.arcCCW = s.arc_ccw();
                    segs.push_back(seg);
                }
                path->setSegments(std::move(segs));
            }
            result = std::move(path);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_text(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto txt = std::make_unique<Eg::AprText>();
            if (protoEntity.has_text_data())
            {
                const auto& td = protoEntity.text_data();
                txt->setFontName(td.font_name().c_str());
                txt->dHeight = td.height();
                txt->dRotation = td.rotation();
                txt->hAlign = static_cast<Eg::AprTextHAlign>(td.h_align());
                txt->vAlign = static_cast<Eg::AprTextVAlign>(td.v_align());
                txt->bBold = td.bold();
                txt->bItalic = td.italic();
                txt->setText(td.text().c_str());
            }
            result = std::move(txt);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_bar_code(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto bc = std::make_unique<Eg::AprBarCode>();
            if (protoEntity.has_barcode_data())
            {
                bc->setData(protoEntity.barcode_data().data().c_str());
                bc->dWidth = protoEntity.barcode_data().width();
                bc->dHeight = protoEntity.barcode_data().height();
            }
            result = std::move(bc);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_qr_code(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto qr = std::make_unique<Eg::AprQRCode>();
            if (protoEntity.has_qrcode_data())
            {
                const auto& qrd = protoEntity.qrcode_data();
                qr->setData(qrd.data().c_str());
                qr->dModuleSize = qrd.module_size();
                const int ecc = qrd.ecc();
                qr->setEcc(ecc >= 0 && ecc <= 3 ? static_cast<Eg::QrEcc>(ecc) : Eg::QrEcc::Medium);
                qr->setBorderSize(qrd.border_size());
            }
            result = std::move(qr);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_image(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto img = std::make_unique<Eg::AprImage>();
            if (protoEntity.has_image_data())
            {
                const auto& id = protoEntity.image_data();
                img->nWidth = id.width();
                img->nHeight = id.height();
                img->ePixelFormat = static_cast<Eg::AprPixelFormat>(id.pixel_format());
                const auto& px = id.pixel_data();
                img->setPixelData(reinterpret_cast<const unsigned char*>(px.data()), px.size());
                img->topLeft = fromProtoVec2(id.top_left());
                img->topRight = fromProtoVec2(id.top_right());
                img->bottomLeft = fromProtoVec2(id.bottom_left());
                img->bottomRight = fromProtoVec2(id.bottom_right());
            }
            result = std::move(img);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_fill_region(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            auto fill = std::make_unique<Eg::AprFillRegion>();
            if (protoEntity.has_fill_region_data())
            {
                const auto& fd = protoEntity.fill_region_data();
                const int vertexSize = fd.vertices_size();
                if (vertexSize > 0)
                {
                    std::vector<Ut::Vec2d> pts;
                    pts.reserve(static_cast<size_t>(vertexSize));
                    for (int j = 0; j < vertexSize; ++j)
                    {
                        pts.push_back(fromProtoVec2(fd.vertices(j)));
                    }
                    // 跨 DLL 通过 POD 访问器设置顶点流
                    fill->setVertices(pts.data(), pts.size());
                }
                const int sourceSize = fd.source_ids_size();
                if (sourceSize > 0)
                {
                    std::vector<Eg::EntityId> ids;
                    ids.reserve(static_cast<size_t>(sourceSize));
                    for (int j = 0; j < sourceSize; ++j)
                    {
                        ids.push_back(static_cast<Eg::EntityId>(fd.source_ids(j)));
                    }
                    fill->setSources(ids.data(), ids.size());
                }
            }
            result = std::move(fill);
        }
        return result;
    }

    std::unique_ptr<Eg::AprEntity> des_mesh(const apr::proto::EntityData& protoEntity)
    {
        std::unique_ptr<Eg::AprEntity> result;
{
            // 3D 网格图元反序列化：顶点、法线、材质属性
            auto mesh = std::make_unique<Eg::AprMeshEntity>();
            if (protoEntity.has_mesh_data())
            {
                const auto& md = protoEntity.mesh_data();

                // 顶点数据
                mesh->vertices.reserve(md.vertices_size());
                for (int j = 0; j < md.vertices_size(); ++j)
                {
                    mesh->vertices.push_back(fromProtoVec3(md.vertices(j)));
                }

                // 法线数据
                mesh->normals.reserve(md.normals_size());
                for (int j = 0; j < md.normals_size(); ++j)
                {
                    mesh->normals.push_back(fromProtoVec3(md.normals(j)));
                }

                // 材质属性
                mesh->ambientColor = Ut::Vec3f(md.ambient_r(), md.ambient_g(), md.ambient_b());
                mesh->diffuseColor = Ut::Vec3f(md.diffuse_r(), md.diffuse_g(), md.diffuse_b());
                mesh->specularColor = Ut::Vec3f(md.specular_r(), md.specular_g(), md.specular_b());
                mesh->shininess = md.shininess();
            }
            result = std::move(mesh);
        }
        return result;
    }

    const DeserializePayloadEntry kDeserializePayloadTable[] = {
        {Eg::EType::POINT, &des_point},
        {Eg::EType::LINE, &des_line},
        {Eg::EType::POLYGON, &des_polygon},
        {Eg::EType::ARC, &des_arc},
        {Eg::EType::CIRCLE, &des_circle},
        {Eg::EType::ELLIPSE, &des_ellipse},
        {Eg::EType::BEZIER2, &des_bezier2},
        {Eg::EType::BEZIER, &des_bezier},
        {Eg::EType::SPLINE, &des_spline},
        {Eg::EType::SMARTLINE, &des_smartline},
        {Eg::EType::PATH, &des_path},
        {Eg::EType::TEXT, &des_text},
        {Eg::EType::BAR_CODE, &des_bar_code},
        {Eg::EType::QR_CODE, &des_qr_code},
        {Eg::EType::IMAGE, &des_image},
        {Eg::EType::FILL_REGION, &des_fill_region},
        {Eg::EType::MESH, &des_mesh},
    };

    std::unique_ptr<Eg::AprEntity> deserializeEntityPayload(
        Eg::EType eType, const apr::proto::EntityData& protoEntity)
    {
        for (const auto& entry : kDeserializePayloadTable)
        {
            if (entry.type == eType)
            {
                return entry.fn(protoEntity);
            }
        }
        return nullptr;
    }
    void AprEntitySerializer::serializeEntity(const Eg::AprEntity& entity, apr::proto::EntityData* out)
    {
        EntityNestingGuard nestingGuard;
        if (entityNestingTooDeep())
        {
            APR_ERRORF("[AprEntitySerializer] Entity nesting depth exceeds %d, nested entity skipped", kMaxEntityNestingDepth);
            return;
        }

        out->set_type(toProtoType(entity.eType));
        out->set_id(entity.id);

        // 图层归属以 AprEntity::layerId() 为准：LayerManager 在 assignEntityToLayer
        // 里同时维护 layerId 与 pLayer，但导出走借出/克隆路径时 pLayer 可能为空，
        // 只读 pLayer 会把归属写丢（审查报告 P-1）。
        const int layerId = entity.layerId();
        if (layerId > 0)
        {
            out->set_layer_id(static_cast<uint32_t>(layerId));
        }

        // MESH 不是 AprEntity2D 的子类，直接 static_cast 是未定义行为；
        // 2D 专有字段只对非 MESH 图元读写。
        if (entity.eType != Eg::EType::MESH)
        {
            const auto& entity2d = static_cast<const Eg::AprEntity2D&>(entity);
            toProtoVec2(entity2d.basePoint, out->mutable_base_point());
            out->set_closed(entity2d.bClosed);
            out->set_ccw(entity2d.bCCW);
        }
        out->set_name(entity.name());
        out->set_visible(entity.visible());
        out->set_locked(entity.locked());
        // 覆盖色（含 alpha）：仅当图元本来就有覆盖色时写 optional 字段；缺失表示跟随图层颜色
        if (const auto override = entity.overrideColor(); override.has_value())
        {
            out->set_override_argb(detail::colorToArgb(*override));
        }

        serializeEntityPayload(entity, out);

        // 写入包围盒缓存（加载加速用）。
        // 两个跳过条件：
        //   1. 类型特有数据未写入 —— 未知/不支持的类型无法还原几何，写包围盒无意义；
        //   2. MESH 是 3D 图元，2D 包围盒不参与 2D 空间索引。
        if (out->type_specific_case() != apr::proto::EntityData::TYPE_SPECIFIC_NOT_SET &&
            entity.eType != Eg::EType::MESH)
        {
            const Ut::BBox2d box = entity.getBbox();
            if (box.isValid())
            {
                auto* bboxData = out->mutable_cached_bbox();
                toProtoVec2(box.minPt, bboxData->mutable_min_pt());
                toProtoVec2(box.maxPt, bboxData->mutable_max_pt());
            }
        }
    }

    std::unique_ptr<Eg::AprEntity> AprEntitySerializer::deserializeEntity(const apr::proto::EntityData& protoEntity)
    {
        EntityNestingGuard nestingGuard;
        if (entityNestingTooDeep())
        {
            APR_ERRORF("[AprEntitySerializer] Entity nesting depth exceeds %d, entity dropped", kMaxEntityNestingDepth);
            return nullptr;
        }

        Eg::EType eType = fromProtoType(protoEntity.type());
        std::unique_ptr<Eg::AprEntity> result = deserializeEntityPayload(eType, protoEntity);

        // 设置通用属性（id / basePoint / bClosed / bCCW），deserializeEntity 自包含
        if (result)
        {
            result->id = static_cast<Eg::EntityId>(protoEntity.id());
            // MESH 不是 AprEntity2D：对 3D 网格做强转写 basePoint/bClosed/bCCW
            // 会越界覆盖 AprMeshEntity 自己的字段（未定义行为）。
            if (result->eType != Eg::EType::MESH)
            {
                auto& entity2d = static_cast<Eg::AprEntity2D&>(*result);
                entity2d.basePoint = fromProtoVec2(protoEntity.base_point());
                entity2d.bClosed = protoEntity.closed();
                entity2d.bCCW = protoEntity.ccw();
            }
            result->setName(protoEntity.name().c_str());
            result->setVisible(protoEntity.visible());
            result->setLocked(protoEntity.locked());
            // 覆盖色：字段缺失 = 跟随图层色；存在时原样恢复（含 alpha）
            if (protoEntity.has_override_argb())
            {
                result->setOverrideColor(detail::argbToColor(protoEntity.override_argb()));
            }

            // 回填包围盒缓存，跳过 computeBBox()。
            // 必须放在最后：上方各类型分支构造几何时会 setModified() 失效缓存，
            // 先回填会被冲掉。字段缺失时走现算路径。
            if (protoEntity.has_cached_bbox())
            {
                const auto& bboxData = protoEntity.cached_bbox();
                result->seedBBoxCache(Ut::BBox2d(fromProtoVec2(bboxData.min_pt()), fromProtoVec2(bboxData.max_pt())));
            }
        }

        return result;
    }
}  // namespace Fio