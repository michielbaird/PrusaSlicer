#pragma once

#include "libslic3r/SliceHook.hpp"

#include <functional>
#include <memory>
#include <string>

namespace Slic3r::Biz::Slicing {

/**
 * @brief Makes the slice hook of the plugin with the given id. Throws when there is no such plugin
 * or it does not load. Called on the main thread.
 */
using SliceHookProvider =
    std::function<std::shared_ptr<const ISliceHook>(const std::string& plugin_id)>;

} // namespace Slic3r::Biz::Slicing
