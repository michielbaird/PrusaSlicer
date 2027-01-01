#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <boost/filesystem.hpp>
#include <boost/nowide/fstream.hpp>

#include "Slic3r/App/Lua/SliceHookPlugins.hpp"
#include "Slic3r/Biz/Slicing/TestUtils.hpp"

using namespace Slic3r;
using Biz::Slicing::StatusCode;
using Catch::Matchers::ContainsSubstring;
using Domain::SlicingId;
using Test::SlicingFixture;

namespace {

namespace fs = boost::filesystem;

/// A directory of installed plugins holding one bundle with one slicing plugin.
struct InstalledPlugin
{
    fs::path root{fs::temp_directory_path() / fs::unique_path("slice-plugin-%%%%-%%%%")};

    explicit InstalledPlugin(const std::string& body)
    {
        const fs::path bundle = root / "com.example.test";
        fs::create_directories(bundle);
        boost::nowide::ofstream((bundle / "manifest.json").string()) << R"json({
            "id": "com.example.test", "name": "Test", "license": "AGPL-3.0-only",
            "min_slicer_version": "3.0.0-alpha11", "version": "1.0.0", "author": "test",
            "required_apis": { "slice.plugin": "1.0.0" }
        })json";
        this->write(body);
        registry.scan(root.string(), false);
    }

    ~InstalledPlugin() { fs::remove_all(root); }

    void write(const std::string& body) const
    {
        boost::nowide::ofstream((root / "com.example.test" / "walls.lua").string())
            << "info = { id = \"walls\", type = \"slice.plugin\" }\n" << body;
    }

    App::Lua::PluginRegistry registry;

    Biz::Slicing::SliceHookProvider provider()
    {
        return App::Lua::slice_hook_provider(
            [this]() -> const auto& { return registry.plugins(); }
        );
    }
};

constexpr const char* plugin_id = "com.example.test.walls";

struct ErrorListener : Biz::Slicing::IStatusListener
{
    void on_status_changed(const Biz::Slicing::StatusUpdate update, const SlicingId) override
    {
        errors.insert(errors.end(), update.errors_to_append.begin(), update.errors_to_append.end());
    }

    std::vector<Biz::Slicing::Error> errors;
};

struct Bed
{
    SlicingFixture& fixture;
    Test::ModelOnBed input{Test::get_cubes_model(1, 5)};
    SlicingId id{0, input.bed_instance.id().id};

    void choose_plugin(const std::string& name)
    {
        std::get<Domain::ConfigPackFDM>(input.config).print.items.opt("slice_plugin").set(name);
        fixture.slicing.update_process(
            input.model, input.project_metadata, input.preset_metadata, input.config,
            input.bed_instance
        );
    }

    /// Slice and return how it ended.
    StatusCode slice()
    {
        fixture.status_listener.status_events.clear();
        fixture.slicing.slice_bed(id);
        const auto ended = [](const Test::StatusEvents& events) {
            return !events.empty()
                && (events.back().status_code == StatusCode::Finished
                    || events.back().status_code == StatusCode::InvalidData);
        };
        REQUIRE(Test::wait_for_status(
            fixture.dispatcher, fixture.status_listener, std::chrono::seconds{20}, ended
        ));
        return fixture.status_listener.status_events.back().status_code;
    }
};

std::string message_of(const Biz::Slicing::Error& error)
{
    REQUIRE(error.code == Biz::Slicing::ErrorCode::SlicePlugin);
    return std::get<Biz::Slicing::SlicePluginErrorPayload>(error.payload).message;
}

} // namespace

TEST_CASE_METHOD(
    SlicingFixture, "A slicing plugin named in the print settings runs", "[slicing][lua][timeout]"
)
{
    InstalledPlugin plugin{"function process_layer(layer) error('the plugin ran') end"};
    ErrorListener listener;
    slicing.add_listener<Biz::Slicing::IStatusListener>(&listener);
    slicing.set_slice_hook_provider(plugin.provider());
    Bed bed{*this};

    bed.choose_plugin(plugin_id);
    CHECK(bed.slice() == StatusCode::InvalidData);
    REQUIRE_FALSE(listener.errors.empty());
    CHECK_THAT(message_of(listener.errors.back()), ContainsSubstring("the plugin ran"));

    // Without the setting the plugin is left alone.
    bed.choose_plugin("");
    CHECK(bed.slice() == StatusCode::Finished);
}

TEST_CASE_METHOD(
    SlicingFixture, "An edited slicing plugin slices again", "[slicing][lua][timeout]"
)
{
    InstalledPlugin plugin{"function process_layer(layer) end"};
    ErrorListener listener;
    slicing.add_listener<Biz::Slicing::IStatusListener>(&listener);
    slicing.set_slice_hook_provider(plugin.provider());
    Bed bed{*this};

    bed.choose_plugin(plugin_id);
    CHECK(bed.slice() == StatusCode::Finished);

    plugin.write("function process_layer(layer) error('second version') end");
    bed.choose_plugin(plugin_id); // same settings
    CHECK(bed.slice() == StatusCode::InvalidData);
    CHECK_THAT(message_of(listener.errors.back()), ContainsSubstring("second version"));
}

TEST_CASE_METHOD(
    SlicingFixture, "A missing slicing plugin stops the slicing", "[slicing][lua][timeout]"
)
{
    InstalledPlugin plugin{"function process_layer(layer) end"};
    ErrorListener listener;
    slicing.add_listener<Biz::Slicing::IStatusListener>(&listener);
    slicing.set_slice_hook_provider(plugin.provider());
    Bed bed{*this};

    bed.choose_plugin("com.example.test.nothing");
    REQUIRE(Test::wait_for_status(
        dispatcher, status_listener, std::chrono::seconds{20},
        [](const Test::StatusEvents& events)
        { return !events.empty() && events.back().status_code == StatusCode::InvalidData; }
    ));
    CHECK(slicing.get_status(bed.id) == StatusCode::InvalidData);
    REQUIRE_FALSE(listener.errors.empty());
    CHECK_THAT(message_of(listener.errors.back()), ContainsSubstring("com.example.test.nothing"));

    bed.choose_plugin(plugin_id);
    CHECK(bed.slice() == StatusCode::Finished);
}
