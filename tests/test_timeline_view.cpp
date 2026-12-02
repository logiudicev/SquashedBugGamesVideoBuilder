#include "core/TimelineView.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace tbr;
using Catch::Approx;

TEST_CASE("the timeline starts with the whole edit in view", "[timeline]") {
    const TimelineView view;
    CHECK(view.visibleFrames(3600) == Approx(3600));
    CHECK(view.fractionOf(1800, 3600) == Approx(0.5));
    CHECK(view.frameAt(0.25, 3600) == Approx(900));
}

TEST_CASE("zooming keeps the frame under the pointer where it is", "[timeline]") {
    TimelineView view;
    // The pointer is 30 % of the way across, over frame 1080.
    view.zoomAround(0.3, 2.0, 3600);
    CHECK(view.zoom == Approx(2.0));
    CHECK(view.visibleFrames(3600) == Approx(1800));
    CHECK(view.frameAt(0.3, 3600) == Approx(1080));
    view.zoomAround(0.3, 4.0, 3600);
    CHECK(view.frameAt(0.3, 3600) == Approx(1080));
    // Zooming back out past the whole edit stops at the whole edit.
    view.zoomAround(0.3, 0.01, 3600);
    CHECK(view.zoom == Approx(1.0));
    CHECK(view.scroll == Approx(0.0));
}

TEST_CASE("the view cannot leave the edit or zoom in without limit", "[timeline]") {
    TimelineView view;
    view.zoomAround(1.0, 1e9, 3600);
    CHECK(view.zoom == Approx(TimelineView::maxZoom(3600)));
    CHECK(view.visibleFrames(3600) == Approx(20));
    CHECK(view.scroll + view.visibleFrames(3600) == Approx(3600));
    view.pan(1e9, 3600);
    CHECK(view.scroll == Approx(3580));
    view.pan(-1e9, 3600);
    CHECK(view.scroll == Approx(0));
    // An empty or tiny edit is safe.
    TimelineView empty;
    empty.zoomAround(0.5, 8.0, 0);
    CHECK(empty.zoom == Approx(1.0));
    CHECK(empty.visibleFrames(0) == Approx(1.0));
}

TEST_CASE("the view follows the playhead only when it leaves", "[timeline]") {
    TimelineView view;
    view.zoomAround(0.0, 4.0, 4000);  // frames 0 to 1000 visible
    view.reveal(500, 4000);
    CHECK(view.scroll == Approx(0));
    view.reveal(1001, 4000);  // just off the right edge
    CHECK(view.scroll == Approx(101));
    CHECK(view.fractionOf(1001, 4000) == Approx(0.9));
    view.reveal(50, 4000);  // off the left edge
    CHECK(view.scroll == Approx(0));
    // A shorter edit pulls the view back inside it.
    view.pan(3000, 4000);
    view.clamp(1200);
    CHECK(view.scroll + view.visibleFrames(1200) <= Approx(1200));
    view.fit();
    CHECK(view.zoom == 1.0);
}
