#pragma once

#include "Slic3r/App/Lua/PluginRegistry.hpp"
#include "Slic3r/Biz/Slicing/SliceHookProvider.hpp"

#include <functional>

namespace Slic3r::App::Lua {

/**
 * @brief Slice hooks made from the installed plugins of type slice.plugin.
 *
 * @param plugins Returns the installed plugins. Asked anew for every hook.
 */
Biz::Slicing::SliceHookProvider slice_hook_provider(
    std::function<const PluginRegistry::Plugins&()> plugins
);

} // namespace Slic3r::App::Lua
