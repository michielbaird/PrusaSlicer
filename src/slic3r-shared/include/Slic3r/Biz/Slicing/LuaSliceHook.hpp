#pragma once

#include "libslic3r/SliceHook.hpp"

#include <memory>
#include <string>

namespace Slic3r::Biz::Slicing {

/**
 * @brief A slice hook written in Lua: the script defines process_layer(layer).
 *
 * Every worker thread runs the script in its own sandboxed interpreter, so the script must not
 * expect state to carry over from one layer to another.
 */
class LuaSliceHook : public ISliceHook
{
public:
    /**
     * @brief Load the script. Throws Biz::Lua::LuaException when it does not load or does not
     * define process_layer.
     */
    explicit LuaSliceHook(std::string source);
    ~LuaSliceHook() override;

    void process_layer(SliceHookLayer& layer) const override;
    std::string fingerprint() const override;

private:
    struct Interpreters;

    std::string m_source;
    std::unique_ptr<Interpreters> m_interpreters;
};

} // namespace Slic3r::Biz::Slicing
