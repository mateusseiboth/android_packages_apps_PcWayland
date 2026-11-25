#include <cmath>

#include "core/scale.h"
#include "tests/check.hh"

using namespace pcwl;

static bool near(double a, double b) { return std::fabs(a - b) < 1e-4; }

static void outputScalesRoundTheDensityUp() {
    CHECK_EQ(outputScaleFor(1.0), 1);
    CHECK_EQ(outputScaleFor(1.25), 2);
    CHECK_EQ(outputScaleFor(2.0), 2);
    CHECK_EQ(fractionalScaleFor(1.5), 180u);
    CHECK_EQ(fractionalScaleFor(1.0), 120u);
}

static void logicalSizesDivideByTheDensity() {
    Size size = logicalSizeOf(1500, 900, 1.5);
    CHECK_EQ(size.width, 1000);
    CHECK_EQ(size.height, 600);
    CHECK_EQ(pixelsOf(1000, 1.5), 1500);
}

static void aPlainBufferIsItsOwnSizeOverTheScale() {
    SurfaceContent c{400, 300, 2};
    SizeResult r = surfaceSizeOf(c);
    CHECK_EQ(r.error, SizeError::None);
    CHECK_EQ(r.width, 200);
    CHECK_EQ(r.height, 150);
}

static void aBufferThatTheScaleDoesNotDivideIsAnError() {
    SurfaceContent c{401, 300, 2};
    CHECK_EQ(surfaceSizeOf(c).error, SizeError::NotDivisible);
}

static void theViewportDestinationWins() {
    SurfaceContent c{1500, 900, 1};
    c.destination = {1000, 600};
    SizeResult r = surfaceSizeOf(c);
    CHECK_EQ(r.width, 1000);
    CHECK_EQ(r.height, 600);
}

static void aSourceWithoutDestinationMustBeIntegral() {
    SurfaceContent c{100, 100, 1};
    c.source = {0, 0, 10.5, 10};
    CHECK_EQ(surfaceSizeOf(c).error, SizeError::BadSource);
    c.source = {0, 0, 10, 20};
    SizeResult r = surfaceSizeOf(c);
    CHECK_EQ(r.width, 10);
    CHECK_EQ(r.height, 20);
}

static void aSourceOutsideTheBufferIsAnError() {
    SurfaceContent c{100, 100, 1};
    c.source = {50, 50, 60, 10};
    c.destination = {10, 10};
    CHECK_EQ(surfaceSizeOf(c).error, SizeError::SourceOutside);
}

static void aFractionalClientIsShownOneToOne() {
    // A fractional-scale client at 1.5 renders 1500x900 and asks for a 1000x600 surface.
    SurfaceContent c{1500, 900, 1};
    c.destination = {1000, 600};
    Placement p = placementOf(c, 1.5);
    CHECK(p.crop == (Rect{0, 0, 1500, 900}));
    CHECK(near(p.scaleX, 1.0));
    CHECK(near(p.scaleY, 1.0));
}

static void aScale2ClientIsShrunkAtDensity15() {
    SurfaceContent c{2000, 1200, 2};
    Placement p = placementOf(c, 1.5);
    CHECK(near(p.scaleX, 0.75));
    CHECK(near(p.scaleY, 0.75));
}

static void theSourceCropIsInBufferPixels() {
    SurfaceContent c{400, 400, 2};
    c.source = {10, 20, 50, 60};
    Placement p = placementOf(c, 1.0);
    CHECK(p.crop == (Rect{20, 40, 100, 120}));
    CHECK(near(p.scaleX, 0.5));
}

int main() {
    RUN(outputScalesRoundTheDensityUp);
    RUN(logicalSizesDivideByTheDensity);
    RUN(aPlainBufferIsItsOwnSizeOverTheScale);
    RUN(aBufferThatTheScaleDoesNotDivideIsAnError);
    RUN(theViewportDestinationWins);
    RUN(aSourceWithoutDestinationMustBeIntegral);
    RUN(aSourceOutsideTheBufferIsAnError);
    RUN(aFractionalClientIsShownOneToOne);
    RUN(aScale2ClientIsShrunkAtDensity15);
    RUN(theSourceCropIsInBufferPixels);
    return CHECK_DONE();
}
