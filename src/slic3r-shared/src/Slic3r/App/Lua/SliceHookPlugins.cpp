#include "Slic3r/App/Lua/SliceHookPlugins.hpp"

#include "Slic3r/Biz/Lua/LuaException.hpp"
#include "Slic3r/Biz/Slicing/LuaSliceHook.hpp"

#include <boost/nowide/fstream.hpp>
#include <fmt/format.h>

#include <sstream>

namespace Slic3r::App::Lua {

Biz::Slicing::SliceHookProvider slice_hook_provider(
    std::function<const PluginRegistry::Plugins&()> plugins
)
{
    return [plugins = std::move(plugins)](const std::string& plugin_id)
    {
        const PluginRegistry::Plugins& installed = plugins();
        const auto it = installed.find(plugin_id);
        if (it == installed.end() || it->second.meta().type != PluginType::SlicePlugin)
            throw Biz::Lua::LuaException(
                fmt::format("There is no installed slicing plugin '{}'", plugin_id)
            );

        boost::nowide::ifstream file(it->second.path());
        if (!file.is_open())
            throw Biz::Lua::LuaException(fmt::format("Cannot read {}", it->second.path()));
        std::stringstream source;
        source << file.rdbuf();
        return std::make_shared<Biz::Slicing::LuaSliceHook>(source.str());
    };
}

} // namespace Slic3r::App::Lua
