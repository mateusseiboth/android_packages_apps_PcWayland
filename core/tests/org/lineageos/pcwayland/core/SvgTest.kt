package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.abs

class SvgPathTest {
    @Test
    fun relativeCommandsBecomeAbsolute() {
        val ops = SvgPath.parse("m10 10 l5 0 h5 v5 z")
        assertEquals(
            listOf(PathOp.Move(10.0, 10.0), PathOp.Line(15.0, 10.0), PathOp.Line(20.0, 10.0), PathOp.Line(20.0, 15.0), PathOp.Close),
            ops,
        )
    }

    @Test
    fun implicitRepeatsAndPackedNumbers() {
        val ops = SvgPath.parse("M0,0L1-1.5.5.5")
        assertEquals(listOf(PathOp.Move(0.0, 0.0), PathOp.Line(1.0, -1.5), PathOp.Line(0.5, 0.5)), ops)
    }

    @Test
    fun movesAfterTheFirstPairAreLines() {
        assertEquals(listOf(PathOp.Move(1.0, 1.0), PathOp.Line(3.0, 4.0)), SvgPath.parse("m1 1 2 3"))
    }

    @Test
    fun smoothCurvesReflectTheLastControlPoint() {
        val ops = SvgPath.parse("M0 0 C0 10 10 10 10 0 S20 -10 20 0")
        assertEquals(PathOp.Cubic(10.0, -10.0, 20.0, -10.0, 20.0, 0.0), ops[2])
        val quads = SvgPath.parse("M0 0 Q5 10 10 0 T20 0")
        assertEquals(PathOp.Quad(15.0, -10.0, 20.0, 0.0), quads[2])
    }

    @Test
    fun arcsBecomeCubicsEndingAtTheTarget() {
        val ops = SvgPath.parse("M0 0 A10 10 0 0 1 20 0")
        assertTrue(ops.drop(1).all { it is PathOp.Cubic })
        val last = ops.last() as PathOp.Cubic
        assertEquals(20.0, last.x, 1e-9)
        assertEquals(0.0, last.y, 1e-9)
        // A half circle above the chord (sweep 1 in a y-down space goes through y = -10).
        val middle = ops.filterIsInstance<PathOp.Cubic>().minOf { minOf(it.y1, it.y2, it.y) }
        assertTrue(middle < -9.0)
    }

    @Test
    fun brokenDataKeepsWhatCameBefore() {
        assertEquals(listOf(PathOp.Move(1.0, 2.0)), SvgPath.parse("M1 2 L x"))
    }
}

class SvgStyleTest {
    @Test
    fun colorsInEveryNotation() {
        assertEquals(0xFFFF0000.toInt(), SvgColor.parse("#f00"))
        assertEquals(0xFF336699.toInt(), SvgColor.parse("#336699"))
        assertEquals(0xFF0A141E.toInt(), SvgColor.parse("rgb(10, 20, 30)"))
        assertEquals(0xFF008000.toInt(), SvgColor.parse("green"))
        assertNull(SvgColor.parse("none"))
        assertNull(SvgColor.parse("bogus"))
    }

    @Test
    fun transformsCompose() {
        val m = SvgTransform.parse("translate(10 20) scale(2)")
        assertEquals(Point(12.0, 22.0), m.apply(Point(1.0, 1.0)))
        val r = SvgTransform.parse("rotate(90)")
        val p = r.apply(Point(1.0, 0.0))
        assertTrue(abs(p.x) < 1e-9 && abs(p.y - 1.0) < 1e-9)
        val about = SvgTransform.parse("rotate(180, 5, 5)").apply(Point(0.0, 0.0))
        assertTrue(abs(about.x - 10.0) < 1e-9 && abs(about.y - 10.0) < 1e-9)
        assertEquals(Point(3.0, 4.0), SvgTransform.parse("matrix(1 0 0 1 2 3)").apply(Point(1.0, 1.0)))
    }
}

class SvgDocumentTest {
    private fun parse(body: String, viewBox: String = "0 0 48 48") =
        Svg.parse("""<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" width="48" height="48" viewBox="$viewBox">$body</svg>""")!!

    @Test
    fun theViewBoxAndShapesAreRead() {
        val image = parse("""<rect x="4" y="4" width="40" height="40" fill="#336699"/><circle cx="24" cy="24" r="8" fill="red" stroke="#fff" stroke-width="2"/>""")
        assertEquals(Box(0.0, 0.0, 48.0, 48.0), image.viewBox)
        assertEquals(2, image.shapes.size)
        assertEquals(SvgFill.Solid(0xFF336699.toInt()), image.shapes[0].fill)
        assertEquals(SvgFill.Solid(0xFFFFFFFF.toInt()), image.shapes[1].stroke)
        assertEquals(2.0, image.shapes[1].strokeWidth, 0.0)
    }

    @Test
    fun groupsPassTheirStyleAndTransformDown() {
        val image = parse("""<g fill="#00ff00" transform="translate(10 0)" opacity="0.5"><path d="M0 0 H5 V5 Z"/></g>""")
        val shape = image.shapes.single()
        assertEquals(SvgFill.Solid(0xFF00FF00.toInt()), shape.fill)
        assertEquals(Point(10.0, 0.0), shape.transform.apply(Point(0.0, 0.0)))
        assertEquals(0.5, shape.opacity, 1e-9)
    }

    @Test
    fun styleAttributesWinOverPresentationAttributes() {
        val image = parse("""<path d="M0 0 H5 V5 Z" fill="red" style="fill:#0000ff; fill-opacity:0.5; fill-rule:evenodd"/>""")
        val shape = image.shapes.single()
        assertEquals(SvgFill.Solid(0x800000FF.toInt()), shape.fill)
        assertTrue(shape.isEvenOdd)
    }

    @Test
    fun theDefaultFillIsBlackAndNoneHides() {
        val image = parse("""<path d="M0 0 H5 V5 Z"/><path d="M0 0 H5" fill="none" stroke="black"/>""")
        assertEquals(SvgFill.Solid(0xFF000000.toInt()), image.shapes[0].fill)
        assertNull(image.shapes[1].fill)
    }

    @Test
    fun gradientsResolveTheirStopsThroughHref() {
        val image = parse(
            """<defs>
                 <linearGradient id="base"><stop offset="0" stop-color="#fff"/><stop offset="1" stop-color="#000" stop-opacity="0.5"/></linearGradient>
                 <linearGradient id="g" xlink:href="#base" x1="0" y1="0" x2="0" y2="48" gradientUnits="userSpaceOnUse"/>
                 <radialGradient id="r" cx="0.5" cy="0.5" r="0.5"><stop offset="0.5" style="stop-color:red"/><stop offset="1" stop-color="blue"/></radialGradient>
                 <radialGradient id="one"><stop offset="0" stop-color="red"/></radialGradient>
               </defs>
               <rect width="48" height="48" fill="url(#g)"/><circle cx="24" cy="24" r="10" fill="url(#r)"/><circle r="1" fill="url(#one)"/>""",
        )
        val linear = image.shapes[0].fill as SvgFill.Linear
        assertEquals(listOf(GradientStop(0.0, 0xFFFFFFFF.toInt()), GradientStop(1.0, 0x80000000.toInt())), linear.stops)
        assertEquals(48.0, linear.y2, 0.0)
        assertTrue(!linear.isBoundingBox)
        val radial = image.shapes[1].fill as SvgFill.Radial
        assertTrue(radial.isBoundingBox)
        assertEquals(0.5, radial.r, 0.0)
        assertEquals(listOf(GradientStop(0.5, 0xFFFF0000.toInt()), GradientStop(1.0, 0xFF0000FF.toInt())), radial.stops)
        // One stop paints that stop's color (SVG 1.1, 13.2.4).
        assertEquals(SvgFill.Solid(0xFFFF0000.toInt()), image.shapes[2].fill)
    }

    @Test
    fun hiddenElementsAndDefsAreNotDrawn() {
        val image = parse("""<defs><path d="M0 0 H5 V5 Z"/></defs><path d="M0 0 H5 V5 Z" display="none"/><g style="display:none"><circle r="3"/></g>""")
        assertEquals(0, image.shapes.size)
    }

    @Test
    fun withoutAViewBoxTheSizeIsTheBox() {
        val image = Svg.parse("""<svg xmlns="http://www.w3.org/2000/svg" width="32px" height="16"><rect width="1" height="1"/></svg>""")!!
        assertEquals(Box(0.0, 0.0, 32.0, 16.0), image.viewBox)
    }

    @Test
    fun polygonsLinesAndEllipsesAreShapes() {
        val image = parse("""<polygon points="0,0 10,0 10,10"/><line x1="0" y1="0" x2="5" y2="5" stroke="red"/><ellipse cx="5" cy="5" rx="5" ry="2"/>""")
        assertEquals(3, image.shapes.size)
        assertEquals(PathOp.Close, image.shapes[0].ops.last())
    }

    @Test
    fun brokenXmlIsNull() {
        assertNull(Svg.parse("<svg><g></svg>"))
        assertNull(Svg.parse("not xml"))
    }
}
