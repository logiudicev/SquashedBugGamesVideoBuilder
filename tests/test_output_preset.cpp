#include "core/OutputPreset.hpp"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>

using namespace tbr;

TEST_CASE("every preset has even dimensions and the aspect it claims", "[preset]") {
    std::set<std::string> ids;
    for (const OutputPreset& preset : outputPresets()) {
        INFO(preset.id);
        CHECK(preset.width % 2 == 0);
        CHECK(preset.height % 2 == 0);
        CHECK(ids.insert(std::string(preset.id)).second);
        switch (preset.aspect) {
            case AspectClass::Landscape16x9: CHECK(preset.width * 9 == preset.height * 16); break;
            case AspectClass::Vertical9x16: CHECK(preset.width * 16 == preset.height * 9); break;
            case AspectClass::Square1x1: CHECK(preset.width == preset.height); break;
            case AspectClass::Portrait4x5: CHECK(preset.width * 5 == preset.height * 4); break;
        }
    }
    CHECK(ids.size() == 8);
}

TEST_CASE("presets are found by id", "[preset]") {
    const auto master = findOutputPreset("16x9-2160p");
    REQUIRE(master);
    CHECK(master->width == 3840);
    CHECK(master->height == 2160);
    CHECK(master->is4k());
    CHECK_FALSE(findOutputPreset("9x16-1080p")->is4k());
    CHECK_FALSE(findOutputPreset("21x9-2160p"));
    CHECK(aspectLabel(AspectClass::Portrait4x5) == "4:5");
}
