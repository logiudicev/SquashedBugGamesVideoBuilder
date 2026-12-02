#include "core/CubeLut.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>

using namespace tbr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("the identity table returns what it is given", "[lut]") {
    const CubeLut lut = CubeLut::identity(17);
    REQUIRE(lut.valid());
    for (const float v : {0.0f, 0.013f, 0.25f, 0.5f, 0.77f, 1.0f}) {
        const float in[3] = {v, 1.0f - v, v * 0.5f};
        float out[3];
        lut.apply(in, out);
        CHECK(out[0] == Approx(in[0]).margin(1e-5));
        CHECK(out[1] == Approx(in[1]).margin(1e-5));
        CHECK(out[2] == Approx(in[2]).margin(1e-5));
    }
    // Out-of-range input is clamped, not read out of bounds.
    const float wild[3] = {-4.0f, 9.0f, 0.5f};
    float out[3];
    lut.apply(wild, out);
    CHECK(out[0] == 0.0f);
    CHECK(out[1] == 1.0f);
}

TEST_CASE("cube files parse, with red varying fastest", "[lut]") {
    const char* text =
        "# a comment\n"
        "TITLE \"Swap red and blue\"\r\n"
        "LUT_3D_SIZE 2\n"
        "DOMAIN_MIN 0.0 0.0 0.0\n"
        "DOMAIN_MAX 1.0 1.0 1.0\n"
        "\n"
        "0 0 0\n0 0 1\n0 1 0\n0 1 1\n1 0 0\n1 0 1\n1 1 0\n1 1 1\n";
    const CubeLutResult result = parseCubeLut(text);
    INFO(result.error);
    REQUIRE(result.ok());
    CHECK(result.lut->title == "Swap red and blue");
    CHECK(result.lut->size == 2);
    const float in[3] = {0.8f, 0.3f, 0.1f};
    float out[3];
    result.lut->apply(in, out);
    CHECK(out[0] == Approx(0.1f));
    CHECK(out[1] == Approx(0.3f));
    CHECK(out[2] == Approx(0.8f));

    const CubeLutResult again = parseCubeLut(cubeLutToText(*result.lut));
    REQUIRE(again.ok());
    CHECK(again.lut->values == result.lut->values);
}

TEST_CASE("broken cube files are explained", "[lut]") {
    CHECK_THAT(parseCubeLut("").error, ContainsSubstring("LUT_3D_SIZE is missing"));
    CHECK_THAT(parseCubeLut("LUT_3D_SIZE 2\n0 0 0\n").error, ContainsSubstring("expected 8 colour rows for size 2, found 1"));
    CHECK_THAT(parseCubeLut("0 0 0\n").error, ContainsSubstring("line 1: colour values appear before"));
    CHECK_THAT(parseCubeLut("LUT_3D_SIZE 2\n0 0 zero\n").error, ContainsSubstring("line 2: expected three numbers"));
    CHECK_THAT(parseCubeLut("LUT_3D_SIZE 1\n").error, ContainsSubstring("between 2 and 129"));
    CHECK_THAT(parseCubeLut("LUT_1D_SIZE 16\n").error, ContainsSubstring("1D table"));
    CHECK_THAT(parseCubeLut("LUT_3D_SIZE 2\nDOMAIN_MAX 2 2 2\n").error, ContainsSubstring("range 0 to 1"));
    CHECK_THAT(parseCubeLut("LUT_3D_SIZE 2\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n0 0 0\n").error,
               ContainsSubstring("more colour values"));
    CHECK_THAT(loadCubeLut("/no/such.cube").error, ContainsSubstring("cannot open"));
}

TEST_CASE("the bundled looks load and keep black black and white white", "[lut]") {
    const std::filesystem::path dir = std::filesystem::path(TBR_SOURCE_DIR) / "assets" / "luts";
    int count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".cube") continue;
        ++count;
        const CubeLutResult result = loadCubeLut(entry.path());
        INFO(entry.path().string() << ": " << result.error);
        REQUIRE(result.ok());
        const float black[3] = {0, 0, 0}, white[3] = {1, 1, 1};
        float out[3];
        result.lut->apply(black, out);
        CHECK(std::max({out[0], out[1], out[2]}) <= 0.02f);
        result.lut->apply(white, out);
        CHECK(std::min({out[0], out[1], out[2]}) >= 0.95f);
    }
    CHECK(count >= 2);
}
