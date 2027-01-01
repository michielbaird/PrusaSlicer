#include "Slic3r/Biz/Slicing/LuaSliceHook.hpp"

#include "Slic3r/Biz/Lua/LuaEngine.hpp"
#include "Slic3r/Biz/Lua/LuaException.hpp"
#include "libslic3r/SlicingStatus.hpp"

#include <fmt/format.h>
#include <oneapi/tbb/enumerable_thread_specific.h>

#include <optional>

namespace Slic3r::Biz::Slicing {

namespace {

const char* role_name(const SliceHookWall::Role role)
{
    switch (role) {
    case SliceHookWall::Role::ExternalPerimeter: return "external";
    case SliceHookWall::Role::OverhangPerimeter: return "overhang";
    case SliceHookWall::Role::Perimeter: break;
    }
    return "inner";
}

sol::table points_table(sol::state_view lua, const std::vector<SliceHookWall::Point>& points)
{
    sol::table out = lua.create_table(static_cast<int>(points.size()), 0);
    for (size_t i = 0; i < points.size(); ++i)
        out[i + 1] = lua.create_table_with("x", points[i].x, "y", points[i].y);
    return out;
}

/// The layer as the script sees it. Wall ids start at 1.
struct ScriptLayer
{
    SliceHookLayer* layer;

    SliceHookWall& wall(const size_t id) const
    {
        if (id < 1 || id > layer->walls.size())
            throw Lua::LuaException(fmt::format("There is no wall {} on this layer", id));
        return layer->walls[id - 1];
    }
};

double number(const sol::table& def, const char* key, const std::optional<double> fallback = {})
{
    const sol::object value = def[key];
    if (value.is<double>())
        return value.as<double>();
    if (!value.valid() && fallback)
        return *fallback;
    throw Lua::LuaException(fmt::format("add_path needs a number '{}'", key));
}

void add_path(const ScriptLayer& self, const sol::table& def)
{
    const size_t like         = static_cast<size_t>(number(def, "like"));
    const SliceHookWall& wall = self.wall(like);

    SliceHookPath path;
    path.like        = like - 1;
    path.z_below     = number(def, "z_below");
    path.height      = number(def, "height");
    path.width       = number(def, "width", wall.width);
    path.flow_factor = number(def, "flow", 1.);

    const sol::optional<sol::table> points = def["points"];
    if (!points)
        throw Lua::LuaException("add_path needs a list of points");
    for (size_t i = 1; i <= points->size(); ++i) {
        const sol::table point = points->get<sol::table>(i);
        path.points.push_back({number(point, "x"), number(point, "y")});
    }
    if (def.get_or("closed", false) && !path.points.empty()) {
        const SliceHookWall::Point first = path.points.front();
        if (first.x != path.points.back().x || first.y != path.points.back().y)
            path.points.push_back(first);
    }
    self.layer->added.push_back(std::move(path));
}

void register_types(sol::state& state)
{
    state.new_usertype<ScriptLayer>(
        "SliceLayer", sol::no_constructor,
        "index", sol::readonly_property([](const ScriptLayer& self) { return self.layer->index + 1; }),
        "print_z", sol::readonly_property([](const ScriptLayer& self) { return self.layer->print_z; }),
        "height", sol::readonly_property([](const ScriptLayer& self) { return self.layer->height; }),
        "outline", [](const ScriptLayer& self, sol::this_state ts) {
            sol::state_view lua(ts);
            sol::table out = lua.create_table();
            for (size_t i = 0; i < self.layer->outline.size(); ++i)
                out[i + 1] = points_table(lua, self.layer->outline[i]);
            return out;
        },
        "walls", [](const ScriptLayer& self, sol::this_state ts) {
            sol::state_view lua(ts);
            sol::table out = lua.create_table();
            for (size_t i = 0; i < self.layer->walls.size(); ++i) {
                const SliceHookWall& wall = self.layer->walls[i];
                out[i + 1] = lua.create_table_with(
                    "id", i + 1,
                    "role", role_name(wall.role),
                    "closed", wall.closed,
                    "width", wall.width,
                    "height", wall.height
                );
            }
            return out;
        },
        "points", [](const ScriptLayer& self, size_t id, sol::this_state ts) {
            return points_table(sol::state_view(ts), self.wall(id).points);
        },
        "scale_flow", [](const ScriptLayer& self, size_t id, double factor) {
            if (!(factor > 0.))
                throw Lua::LuaException("The flow factor must be above zero");
            self.wall(id).flow_factor *= factor;
        },
        "remove_wall", [](const ScriptLayer& self, size_t id) { self.wall(id).remove = true; },
        "add_path", [](const ScriptLayer& self, const sol::table& def) { add_path(self, def); }
    );
}

std::unique_ptr<Lua::LuaEngine> load(const std::string& source)
{
    auto engine = std::make_unique<Lua::LuaEngine>();
    register_types(engine->state());
    const sol::protected_function_result result = engine->state().safe_script(
        source, sol::script_pass_on_error
    );
    if (!result.valid()) {
        const sol::error error = result;
        throw Lua::LuaException(error.what());
    }
    if (!engine->state()["process_layer"].is<sol::protected_function>())
        throw Lua::LuaException("The plugin does not define process_layer(layer)");
    return engine;
}

} // namespace

struct LuaSliceHook::Interpreters
{
    tbb::enumerable_thread_specific<std::unique_ptr<Lua::LuaEngine>> per_thread;
};

LuaSliceHook::LuaSliceHook(std::string source)
    : m_source(std::move(source)), m_interpreters(std::make_unique<Interpreters>())
{
    // Fail here, not in the middle of slicing.
    load(m_source);
}

LuaSliceHook::~LuaSliceHook() = default;

void LuaSliceHook::process_layer(SliceHookLayer& layer) const
{
    std::unique_ptr<Lua::LuaEngine>& engine = m_interpreters->per_thread.local();
    if (!engine)
        engine = load(m_source);
    const sol::protected_function process = engine->state()["process_layer"];
    const sol::protected_function_result result = process(ScriptLayer{&layer});
    if (!result.valid()) {
        const sol::error error = result;
        // The slicing thread only expects slicing errors.
        throw Exception{Error{
            .code    = ErrorCode::SlicePlugin,
            .payload = SlicePluginErrorPayload{error.what()}
        }};
    }
}

std::string LuaSliceHook::fingerprint() const
{
    return m_source;
}

} // namespace Slic3r::Biz::Slicing
