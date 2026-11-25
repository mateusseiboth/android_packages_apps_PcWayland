#include "core/positioner.h"
#include "tests/check.hh"

using namespace pcwl;

static Positioner menuUnder(Rect anchor) {
    Positioner p;
    p.width = 200;
    p.height = 300;
    p.anchorRect = anchor;
    p.anchor = Edge::BottomLeft;
    p.gravity = Edge::BottomRight;
    return p;
}

static void aMenuOpensUnderItsButton() {
    Positioner p = menuUnder({10, 0, 50, 20});
    CHECK(placePopup(p, {0, 0, 800, 600}) == (Rect{10, 20, 200, 300}));
}

static void theOffsetMovesThePopup() {
    Positioner p = menuUnder({10, 0, 50, 20});
    p.offsetX = 5;
    p.offsetY = -3;
    CHECK(placePopup(p, {0, 0, 800, 600}) == (Rect{15, 17, 200, 300}));
}

static void centeredGravityCentersOnTheAnchor() {
    Positioner p;
    p.width = 100;
    p.height = 40;
    p.anchorRect = {100, 100, 20, 20};
    p.anchor = Edge::None;
    p.gravity = Edge::None;
    CHECK(placePopup(p, {0, 0, 800, 600}) == (Rect{60, 90, 100, 40}));
}

static void aPopupWithoutAdjustmentMayLeaveTheBounds() {
    Positioner p = menuUnder({10, 500, 50, 20});
    CHECK(placePopup(p, {0, 0, 800, 600}) == (Rect{10, 520, 200, 300}));
}

static void flipYOpensAboveAtTheBottomEdge() {
    Positioner p = menuUnder({10, 500, 50, 20});
    p.adjustment = kFlipY;
    CHECK(placePopup(p, {0, 0, 800, 600}) == (Rect{10, 200, 200, 300}));
}

static void slideXKeepsItInsideAtTheRightEdge() {
    Positioner p = menuUnder({700, 0, 50, 20});
    p.adjustment = kSlideX;
    CHECK(placePopup(p, {0, 0, 800, 600}) == (Rect{600, 20, 200, 300}));
}

static void flipThatStillDoesNotFitFallsBackToSlide() {
    Positioner p = menuUnder({10, 250, 50, 20});
    p.height = 400;
    p.adjustment = kFlipY | kSlideY;
    CHECK(placePopup(p, {0, 0, 800, 600}) == (Rect{10, 200, 200, 400}));
}

static void resizeShrinksToTheBounds() {
    Positioner p = menuUnder({10, 0, 50, 20});
    p.height = 1000;
    p.adjustment = kResizeY;
    CHECK(placePopup(p, {0, 0, 800, 600}) == (Rect{10, 20, 200, 580}));
}

static void boundsAreRelativeToTheParent() {
    Positioner p = menuUnder({10, 0, 50, 20});
    p.adjustment = kSlideX | kSlideY;
    // The parent popup sits at x=700 of the window: its own coordinates end at 100.
    CHECK(placePopup(p, {-700, 0, 800, 600}) == (Rect{-100, 20, 200, 300}));
}

int main() {
    RUN(aMenuOpensUnderItsButton);
    RUN(theOffsetMovesThePopup);
    RUN(centeredGravityCentersOnTheAnchor);
    RUN(aPopupWithoutAdjustmentMayLeaveTheBounds);
    RUN(flipYOpensAboveAtTheBottomEdge);
    RUN(slideXKeepsItInsideAtTheRightEdge);
    RUN(flipThatStillDoesNotFitFallsBackToSlide);
    RUN(resizeShrinksToTheBounds);
    RUN(boundsAreRelativeToTheParent);
    return CHECK_DONE();
}
