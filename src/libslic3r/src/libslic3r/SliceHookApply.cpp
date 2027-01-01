#include "libslic3r/Print.hpp"

#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/LayerRegion.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/SliceHook.hpp"
#include "libslic3r/SlicingStatus.hpp"

#include <oneapi/tbb/blocked_range.h>
#include <oneapi/tbb/parallel_for.h>

namespace Slic3r {

namespace {

using Biz::Slicing::SliceHookLayer;
using Biz::Slicing::SliceHookWall;

Biz::Slicing::Exception hook_error(const std::string& message)
{
    return Biz::Slicing::Exception{Biz::Slicing::Error{
        .code    = Biz::Slicing::ErrorCode::SlicePlugin,
        .payload = Biz::Slicing::SlicePluginErrorPayload{message}
    }};
}

/// Where a wall shown to the hook is stored.
struct WallSlot
{
    ExtrusionEntityCollection* collection;
    ExtrusionEntity* entity;
    LayerRegion* region;
};

std::vector<SliceHookWall::Point> to_mm(const Domain::Points& points)
{
    std::vector<SliceHookWall::Point> out;
    out.reserve(points.size());
    for (const Domain::Point& point : points) {
        const Vec2d mm = unscale(point);
        out.push_back({mm.x(), mm.y()});
    }
    return out;
}

/// The paths a wall is made of.
std::vector<ExtrusionPath*> paths_of(ExtrusionEntity& entity)
{
    std::vector<ExtrusionPath*> out;
    if (auto* loop = dynamic_cast<ExtrusionLoop*>(&entity)) {
        for (ExtrusionPath& path : loop->paths)
            out.push_back(&path);
    } else if (auto* multi_path = dynamic_cast<ExtrusionMultiPath*>(&entity)) {
        for (ExtrusionPath& path : multi_path->paths)
            out.push_back(&path);
    } else if (auto* path = dynamic_cast<ExtrusionPath*>(&entity)) {
        out.push_back(path);
    }
    return out;
}

SliceHookWall::Role role_of(const ExtrusionRole role)
{
    if (role.is_bridge())
        return SliceHookWall::Role::OverhangPerimeter;
    return role.is_external() ? SliceHookWall::Role::ExternalPerimeter :
                                SliceHookWall::Role::Perimeter;
}

void collect_walls(
    ExtrusionEntityCollection& collection, LayerRegion* region, SliceHookLayer& layer,
    std::vector<WallSlot>& slots
)
{
    for (ExtrusionEntity* entity : collection.entities) {
        if (entity->is_collection()) {
            collect_walls(*static_cast<ExtrusionEntityCollection*>(entity), region, layer, slots);
            continue;
        }
        const std::vector<ExtrusionPath*> paths = paths_of(*entity);
        if (paths.empty())
            continue;
        SliceHookWall wall;
        wall.role   = role_of(entity->role());
        wall.points = to_mm(entity->as_polyline().points);
        wall.closed = entity->is_loop();
        wall.width  = paths.front()->width();
        wall.height = paths.front()->height();
        layer.walls.push_back(std::move(wall));
        slots.push_back({&collection, entity, region});
    }
}

/// The path as the G-code writer wants it. Throws when it does not make sense.
SubLayerPath sub_layer_path(
    const Biz::Slicing::SliceHookPath& added, const double layer_height, const ExtrusionRole role
)
{
    const bool fits = added.z_below >= 0. && added.height > 0. && added.width >= added.height
        && added.z_below + added.height <= layer_height + EPSILON && added.flow_factor > 0.
        && added.points.size() >= 2;
    if (!fits)
        throw hook_error(
            "An added path needs two points or more, and a height and width that fit the layer."
        );

    Domain::Points points;
    points.reserve(added.points.size());
    for (const SliceHookWall::Point& point : added.points)
        points.emplace_back(scaled(Vec2d{point.x, point.y}));

    // Cross section of a line with rounded sides.
    const double area = added.height * (added.width - added.height * (1. - PI / 4.));
    const ExtrusionAttributes attributes{
        role, ExtrusionFlow{area * added.flow_factor, float(added.width), float(added.height)}
    };
    return {added.z_below, ExtrusionPath{Domain::Polyline{std::move(points)}, attributes}};
}

} // namespace

void PrintObject::apply_slice_hook(const Biz::Slicing::ISliceHook& hook)
{
    // Added paths are printed with the tool at hand, and only outside a spiral vase.
    const bool can_add = m_print->extruders().size() <= 1
        && !m_print->config().get<bool>("spiral_vase");

    tbb::parallel_for(
        tbb::blocked_range<size_t>(0, m_layers.size()),
        [this, &hook, can_add](const tbb::blocked_range<size_t>& range) {
            for (size_t layer_idx = range.begin(); layer_idx < range.end(); ++layer_idx) {
                m_print->throw_if_canceled();
                Layer& layer = *m_layers[layer_idx];

                SliceHookLayer view;
                view.index   = layer_idx;
                view.print_z = layer.print_z;
                view.height  = layer.height;
                for (const ExPolygon& island : layer.lslices) {
                    view.outline.push_back(to_mm(island.contour.points));
                    for (const Polygon& hole : island.holes)
                        view.outline.push_back(to_mm(hole.points));
                }
                std::vector<WallSlot> slots;
                for (LayerRegion* region : layer.regions())
                    collect_walls(region->m_perimeters, region, view, slots);

                hook.process_layer(view);

                if (!view.added.empty() && !can_add)
                    throw hook_error(
                        "Adding paths is not supported with several tools or a spiral vase."
                    );
                // Added paths are printed along with the walls, so one has to stay.
                if (!view.added.empty()
                    && std::all_of(view.walls.begin(), view.walls.end(), [](const SliceHookWall& wall) {
                           return wall.remove;
                       }))
                    throw hook_error("A layer with added paths has to keep at least one wall.");

                // Before any wall is deleted: an added path takes its settings from one.
                for (const Biz::Slicing::SliceHookPath& added : view.added) {
                    const WallSlot& slot = slots.at(added.like);
                    slot.region->m_sub_layer_paths.push_back(
                        sub_layer_path(added, layer.height, slot.entity->role())
                    );
                }

                // The collections themselves stay: islands refer to them by position.
                for (size_t i = 0; i < slots.size(); ++i) {
                    const SliceHookWall& wall = view.walls.at(i);
                    auto [collection, entity, region] = slots[i];
                    if (wall.remove) {
                        std::erase(collection->entities, entity);
                        delete entity;
                    } else if (wall.flow_factor != 1.) {
                        for (ExtrusionPath* path : paths_of(*entity)) {
                            ExtrusionAttributes attributes = path->attributes();
                            attributes.mm3_per_mm *= wall.flow_factor;
                            *path = ExtrusionPath(path->polyline, attributes);
                        }
                    }
                }
            }
        }
    );
    m_print->throw_if_canceled();
}

} // namespace Slic3r
