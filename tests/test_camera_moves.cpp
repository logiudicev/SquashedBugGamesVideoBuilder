// The camera's moves within a shot, and the effects over it.
#include "core/CameraMoves.hpp"
#include "core/EditSession.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>

using namespace tbr;
using Catch::Matchers::ContainsSubstring;

namespace {

Clip shot(CameraMove move, double strength = 1.0) {
    Clip clip;
    clip.id = "a";
    clip.source = "s";
    clip.durationFrames = 90;
    clip.hitFrame = 30;
    clip.camera = {move, strength};
    return clip;
}

Project oneShot() {
    Project project;
    project.sources.push_back({"s", "/f/s.mp4", false, 1.0, ColorOverride::Auto, RangeOverride::Auto, {}, {}, {}, {}});
    Cut cut;
    cut.id = "main";
    cut.clips.push_back(shot(CameraMove::Still));
    project.cuts.push_back(cut);
    return project;
}

}  // namespace

TEST_CASE("no camera move ever looks past the edge of the usable picture, wherever the hero is", "[camera]") {
    // A widescreen capture with a trimmed HUD, seen whole, square and tall.
    const Box usable{100, 120, 1720, 900};
    const Box shapes[] = {usable, {500, 120, 900, 900}, {760, 120, 506, 900}};
    for (int m = 0; m < kCameraMoveCount; ++m) {
        INFO(cameraMoveLabel(static_cast<CameraMove>(m)));
        for (const double strength : {0.25, 1.0, 2.0}) {
            const Clip clip = shot(static_cast<CameraMove>(m), strength);
            for (std::int64_t frame = 0; frame < clip.durationFrames; ++frame) {
                const CameraView view = cameraView(clip, frame, 60.0);
                REQUIRE(view.zoom >= 1.0);
                for (const Box& source : shapes) {
                    for (const double x : {0.0, 0.3, 1.0}) {
                        for (const double y : {0.0, 0.6, 1.0}) {
                            const Box seen = cameraCrop(source, usable, view, {x, y});
                            REQUIRE(seen.width > 0.0);
                            REQUIRE(seen.width / seen.height == Catch::Approx(source.width / source.height));
                            REQUIRE(seen.x >= usable.x - 1e-6);
                            REQUIRE(seen.y >= usable.y - 1e-6);
                            REQUIRE(seen.x + seen.width <= usable.x + usable.width + 1e-6);
                            REQUIRE(seen.y + seen.height <= usable.y + usable.height + 1e-6);
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("a still camera changes nothing, and every other move does", "[camera]") {
    const Box usable{0, 0, 1920, 1080};
    for (int m = 0; m < kCameraMoveCount; ++m) {
        const Clip clip = shot(static_cast<CameraMove>(m));
        INFO(cameraMoveLabel(clip.camera.move));
        double most = 0.0;
        for (std::int64_t frame = 0; frame < clip.durationFrames; ++frame) {
            const CameraView view = cameraView(clip, frame, 60.0);
            most = std::max({most, view.zoom - 1.0, std::fabs(view.roll)});
            if (clip.camera.move == CameraMove::Still) {
                const Box seen = cameraCrop(usable, usable, view, {0.2, 0.7});
                REQUIRE(seen.x == Catch::Approx(0.0));
                REQUIRE(seen.width == Catch::Approx(1920.0));
            }
        }
        if (clip.camera.move == CameraMove::Still) CHECK(most == 0.0);
        else CHECK(most > 0.05);
    }
}

TEST_CASE("in widescreen the camera follows the hero found for the square shape", "[camera]") {
    Clip clip = shot(CameraMove::Follow);
    Framing square;
    square.centerX = 0.5;
    square.centerY = 0.6;
    for (int i = 0; i <= 15; ++i) square.follow.push_back(0.3 + 0.4 * i / 15.0);
    clip.framing["1:1"] = square;
    const CameraFocus first = cameraFocus(clip, AspectClass::Landscape16x9, 0), last = cameraFocus(clip, AspectClass::Landscape16x9, 89);
    CHECK(first.x == Catch::Approx(0.3).margin(0.03));
    CHECK(last.x == Catch::Approx(0.7).margin(0.03));
    CHECK(first.y == Catch::Approx(0.6));
    // The hero is nearer the middle of the picture than without the move.
    const Box usable{0, 0, 1920, 1080};
    const Box seen = cameraCrop(usable, usable, cameraView(clip, 0, 60.0), first);
    const double shown = (first.x * 1920.0 - seen.x) / seen.width;
    CHECK(std::fabs(shown - 0.5) < std::fabs(first.x - 0.5));
    // No jumps on the way.
    double before = seen.x;
    for (std::int64_t frame = 1; frame < 90; ++frame) {
        const double x = cameraCrop(usable, usable, cameraView(clip, frame, 60.0), cameraFocus(clip, AspectClass::Landscape16x9, frame)).x;
        REQUIRE(std::fabs(x - before) < 25.0);
        before = x;
    }
}

TEST_CASE("a snap zoom lands on the blow", "[camera]") {
    const Clip clip = shot(CameraMove::SnapZoom);
    REQUIRE(momentOf(clip) == 30);
    CHECK(cameraView(clip, 38, 60.0).zoom > cameraView(clip, 10, 60.0).zoom + 0.1);
}

TEST_CASE("camera moves and shot effects are kept in the project file, and wrong ones refused", "[camera]") {
    for (int m = 1; m < kCameraMoveCount; ++m) {
        for (int e = 1; e < kShotEffectCount; ++e) {
            Project project = oneShot();
            project.cuts[0].clips[0].camera = {static_cast<CameraMove>(m), 1.5};
            project.cuts[0].clips[0].look = {static_cast<ShotEffect>(e), 0.5};
            const auto read = parseProject(projectToJson(project, "/f"), "/f");
            INFO(read.error);
            REQUIRE(read.ok());
            CHECK(read.project->cuts[0].clips[0].camera == project.cuts[0].clips[0].camera);
            CHECK(read.project->cuts[0].clips[0].look == project.cuts[0].clips[0].look);
        }
    }
    CHECK(projectToJson(oneShot(), "/f").find("\"camera\"") == std::string::npos);
    Project wrong = oneShot();
    wrong.cuts[0].clips[0].camera = {CameraMove::PushIn, 9.0};
    CHECK_FALSE(validateProject(wrong).empty());
    std::string text = projectToJson(oneShot(), "/f");
    const auto at = text.find("\"duration_frames\"");
    REQUIRE(at != std::string::npos);
    text.insert(at, R"("camera":{"move":"loop_the_loop"},)");
    CHECK_THAT(parseProject(text, "/f").error, ContainsSubstring("camera"));
}

TEST_CASE("a shot's camera and effect are set, dragged as one undo step, and undone", "[camera][edit]") {
    EditSession session;
    const std::string a = session.appendClip(session.addSource("/captures/fight.mp4"), Time{}, 90);
    REQUIRE(session.setClipCamera(a, {CameraMove::PushIn, 1.0}));
    REQUIRE(session.setClipLook(a, {ShotEffect::Comic, 1.0}));
    for (const double strength : {1.1, 1.2, 1.3}) REQUIRE(session.setClipCamera(a, {CameraMove::PushIn, strength}, true));
    CHECK(session.cut().clips[0].camera.strength == 1.3);
    session.undo();
    CHECK(session.cut().clips[0].camera.strength == 1.0);
    session.undo();
    CHECK(session.cut().clips[0].look.effect == ShotEffect::None);
    CHECK(session.cut().clips[0].camera.move == CameraMove::PushIn);
    CHECK_FALSE(session.setClipCamera(a, {CameraMove::PushIn, 5.0}));
}

TEST_CASE("a video may be any length up to a day, or have no limit", "[camera][length]") {
    for (const double seconds : {0.0, 45.0, 3600.0, kLongestEdit, kNoLimit}) {
        EditSession session;
        EditChoices choices = session.project().edit;
        choices.seconds = seconds;
        REQUIRE(session.setEditChoices(choices));
        const auto read = parseProject(projectToJson(session.project(), "/f"), "/f");
        INFO(read.error);
        REQUIRE(read.ok());
        CHECK(read.project->edit.seconds == seconds);
    }
    CHECK_FALSE(validEditSeconds(-2.0));
    CHECK_FALSE(validEditSeconds(kLongestEdit * 2.0));
}
