#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace Slic3r::Biz::Slicing {

/**
 * @brief One wall extrusion of a layer, as shown to a slice hook. Lengths are in mm.
 */
struct SliceHookWall
{
    enum class Role { ExternalPerimeter, Perimeter, OverhangPerimeter };

    struct Point { double x; double y; };

    Role role{Role::Perimeter};
    std::vector<Point> points;
    bool closed{false};
    double width{0.};
    double height{0.};

    /// Edits requested by the hook.
    double flow_factor{1.};
    bool remove{false};
};

/**
 * @brief An extrusion added within a layer, below or at its top. Lengths are in mm.
 *
 * Added paths are printed before everything else on the layer, the lowest first.
 */
struct SliceHookPath
{
    /// The wall, by position in SliceHookLayer::walls, whose settings and role the path takes.
    size_t like{0};
    std::vector<SliceHookWall::Point> points;
    /// How far the top of the path lies below the top of the layer.
    double z_below{0.};
    double height{0.};
    double width{0.};
    double flow_factor{1.};
};

/**
 * @brief The walls of one layer of one object. Lengths are in mm.
 */
struct SliceHookLayer
{
    /// A closed contour: the border of an island, or of a hole in it.
    using Ring = std::vector<SliceHookWall::Point>;

    size_t index{0};
    double print_z{0.};
    double height{0.};
    std::vector<Ring> outline;
    std::vector<SliceHookWall> walls;

    /// Paths for the hook to add.
    std::vector<SliceHookPath> added;
};

/**
 * @brief Edits the walls of each layer after they are generated and before infill.
 */
class ISliceHook
{
public:
    virtual ~ISliceHook() = default;

    /**
     * @brief Edit one layer. Called concurrently for different layers. Only the edit fields of
     * the walls and the added paths are read back. Throws to abort the slicing.
     */
    virtual void process_layer(SliceHookLayer& layer) const = 0;

    /// Differs whenever the hook would produce a different result.
    virtual std::string fingerprint() const = 0;
};

} // namespace Slic3r::Biz::Slicing
