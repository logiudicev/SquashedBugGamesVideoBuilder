#include "core/SpotlightText.hpp"
#include "core/VideoDescription.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace tbr;
using Catch::Matchers::ContainsSubstring;

namespace {

Time sec(double s) { return Time::fromSecondsRounded(s); }

Project project() {
    Project p;
    p.sources.push_back({"boss", "/caps/Boss Fight.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
    p.sources.push_back({"s2", "/caps/intro-2.mkv", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
    return p;
}

}  // namespace

TEST_CASE("clock times are read the way people write them", "[spotlight]") {
    CHECK(parseClockTime("75") == sec(75));
    CHECK(parseClockTime(" 12.5 ") == sec(12.5));
    CHECK(parseClockTime("1:15.5") == sec(75.5));
    CHECK(parseClockTime("1:01:15") == sec(3675));
    CHECK_FALSE(parseClockTime(""));
    CHECK_FALSE(parseClockTime("1:75"));
    CHECK_FALSE(parseClockTime("1.5:10"));
    CHECK_FALSE(parseClockTime("-3"));
    CHECK_FALSE(parseClockTime("abc"));
    CHECK_FALSE(parseClockTime("1:2:3:4"));
}

TEST_CASE("a move is read from one line of text", "[spotlight]") {
    const MoveParse parsed = parseMoveText("Rising Slash@2 = boss:1:02.5-1:04, intro-2:3-4.25", project(), "m1");
    INFO(parsed.error);
    REQUIRE(parsed.move);
    CHECK(parsed.move->id == "m1");
    CHECK(parsed.move->name == "Rising Slash");
    CHECK(parsed.move->cutSpeed == 2.0);
    REQUIRE(parsed.move->instances.size() == 2);
    CHECK(parsed.move->instances[0] == MoveInstance{"boss", sec(62.5), sec(64)});
    CHECK(parsed.move->instances[1] == MoveInstance{"s2", sec(3), sec(4.25)});
    // By file name, any case, with its extension.
    const MoveParse byFile = parseMoveText("Kick=boss fight.MP4:10-11", project(), "m2");
    REQUIRE(byFile.move);
    CHECK(byFile.move->cutSpeed == 0.0);
    CHECK(byFile.move->instances[0].source == "boss");
}

TEST_CASE("a mistyped move says what is wrong", "[spotlight]") {
    CHECK_THAT(parseMoveText("Rising Slash", project(), "m").error, ContainsSubstring("NAME=VIDEO:IN-OUT"));
    CHECK_THAT(parseMoveText("A@3=boss:1-2", project(), "m").error, ContainsSubstring("0.5, 1, 2 or 4"));
    CHECK_THAT(parseMoveText("A=boss:5", project(), "m").error, ContainsSubstring("start and an end"));
    CHECK_THAT(parseMoveText("A=nope:1-2", project(), "m").error, ContainsSubstring("no video called \"nope\""));
    CHECK_THAT(parseMoveText("A=boss:4-2", project(), "m").error, ContainsSubstring("ends before it starts"));
    CHECK_THAT(parseMoveText("A=boss:x-2", project(), "m").error, ContainsSubstring("VIDEO:IN-OUT"));
    CHECK_THAT(parseMoveText("A=", project(), "m").error, ContainsSubstring("no clips"));
}

TEST_CASE("links are read with or without a label", "[spotlight]") {
    const auto labeled = parseLinkText("Wishlist on Steam=https://store.steampowered.com/app/1?a=b");
    REQUIRE(labeled);
    CHECK(labeled->label == "Wishlist on Steam");
    CHECK(labeled->url == "https://store.steampowered.com/app/1?a=b");
    const auto bare = parseLinkText("https://www.youtube.com/@studio?x=1");
    REQUIRE(bare);
    CHECK(bare->label == "youtube.com");
    CHECK(bare->url == "https://www.youtube.com/@studio?x=1");
    CHECK(parseLinkText("linktr.ee/studio")->label == "linktr.ee");
    CHECK_FALSE(parseLinkText(""));
    CHECK_FALSE(parseLinkText("not a link"));
}

TEST_CASE("addresses are shortened for typing and completed for scanning", "[spotlight]") {
    CHECK(shortAddress("https://www.store.steampowered.com/app/1/") == "store.steampowered.com/app/1");
    CHECK(shortAddress("http://linktr.ee/studio") == "linktr.ee/studio");
    CHECK(shortAddress("  discord.gg/abc  ") == "discord.gg/abc");
    CHECK(shortAddress("www.") == "www.");
    CHECK(fullAddress("discord.gg/abc") == "https://discord.gg/abc");
    CHECK(fullAddress("http://x.io") == "http://x.io");
    CHECK(fullAddress("") == "");
}

TEST_CASE("reveal styles are found by name", "[spotlight]") {
    CHECK(parseRevealStyle("Slash") == RevealStyle::Slash);
    CHECK(parseRevealStyle("freeze frame") == RevealStyle::Freeze);
    CHECK(parseRevealStyle("torn") == RevealStyle::Torn);
    CHECK_FALSE(parseRevealStyle("spin"));
}

TEST_CASE("the video description has the links, then the chapters", "[spotlight]") {
    Project project;
    project.frameRate = rates::fps60;
    Cut cut;
    CHECK(videoDescription(project, cut).empty());
    project.links = {{"Wishlist on Steam", "store.steampowered.com/app/1", true}, {"", "https://discord.gg/x", false}, {"Unfinished", "", true}};
    CHECK(videoDescription(project, cut) == "Wishlist on Steam: https://store.steampowered.com/app/1\nhttps://discord.gg/x\n");
    cut.chapters = {{"Intro", 0}, {"Rising Slash", 60 * 12}, {"Finisher", 60 * 40}};
    CHECK(videoDescription(project, cut) ==
          "Wishlist on Steam: https://store.steampowered.com/app/1\nhttps://discord.gg/x\n\n0:00 Intro\n0:12 Rising Slash\n0:40 Finisher\n");
    project.links.clear();
    CHECK(videoDescription(project, cut) == "0:00 Intro\n0:12 Rising Slash\n0:40 Finisher\n");
}
