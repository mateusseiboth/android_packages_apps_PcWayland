package org.lineageos.pcwayland.core

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.acos
import kotlin.math.ceil
import kotlin.math.cos
import kotlin.math.sin
import kotlin.math.sqrt
import kotlin.math.tan

data class Point(val x: Double, val y: Double)

data class Box(val x: Double, val y: Double, val width: Double, val height: Double)

/** An affine transform [a c e; b d f; 0 0 1], as SVG writes matrix(a b c d e f). */
data class Matrix(val a: Double, val b: Double, val c: Double, val d: Double, val e: Double, val f: Double) {
    fun apply(p: Point) = Point(a * p.x + c * p.y + e, b * p.x + d * p.y + f)

    /** This transform after [inner]: points go through [inner] first. */
    operator fun times(inner: Matrix) = Matrix(
        a * inner.a + c * inner.b, b * inner.a + d * inner.b,
        a * inner.c + c * inner.d, b * inner.c + d * inner.d,
        a * inner.e + c * inner.f + e, b * inner.e + d * inner.f + f,
    )

    companion object {
        val IDENTITY = Matrix(1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
        fun translate(x: Double, y: Double) = Matrix(1.0, 0.0, 0.0, 1.0, x, y)
        fun scale(x: Double, y: Double) = Matrix(x, 0.0, 0.0, y, 0.0, 0.0)
        fun rotate(degrees: Double): Matrix {
            val r = degrees * PI / 180
            return Matrix(cos(r), sin(r), -sin(r), cos(r), 0.0, 0.0)
        }
        fun skewX(degrees: Double) = Matrix(1.0, 0.0, tan(degrees * PI / 180), 1.0, 0.0, 0.0)
        fun skewY(degrees: Double) = Matrix(1.0, tan(degrees * PI / 180), 0.0, 1.0, 0.0, 0.0)
    }
}

/** Absolute path commands; arcs and the shorthand forms are already turned into these. */
sealed interface PathOp {
    data class Move(val x: Double, val y: Double) : PathOp
    data class Line(val x: Double, val y: Double) : PathOp
    data class Quad(val x1: Double, val y1: Double, val x: Double, val y: Double) : PathOp
    data class Cubic(val x1: Double, val y1: Double, val x2: Double, val y2: Double, val x: Double, val y: Double) : PathOp
    data object Close : PathOp
}

/** SVG path data ("d"). Parsing stops at the first error and keeps what came before (as browsers do). */
object SvgPath {
    fun parse(data: String): List<PathOp> = Parser(data).run()

    private class Parser(private val text: String) {
        private val ops = mutableListOf<PathOp>()
        private var at = 0
        private var x = 0.0
        private var y = 0.0
        private var startX = 0.0
        private var startY = 0.0
        private var controlX = 0.0
        private var controlY = 0.0
        private var last = ' '

        fun run(): List<PathOp> {
            var command = ' '
            while (true) {
                skipSeparators()
                if (at >= text.length) break
                val c = text[at]
                if (c.isLetter()) {
                    command = c
                    at++
                } else if (command == ' ' || command in "zZ") {
                    break
                }
                if (!step(command)) break
                if (command == 'm') command = 'l'
                if (command == 'M') command = 'L'
            }
            return ops
        }

        private fun step(command: Char): Boolean {
            val relative = command.isLowerCase()
            val handler = HANDLERS[command.uppercaseChar()] ?: return false
            return runCatching { handler(this, relative) }.getOrDefault(false)
        }

        private fun skipSeparators() {
            while (at < text.length && (text[at].isWhitespace() || text[at] == ',')) at++
        }

        private fun number(): Double {
            skipSeparators()
            val match = NUMBER.find(text, at)?.takeIf { it.range.first == at } ?: throw IllegalArgumentException("number")
            at = match.range.last + 1
            return match.value.toDouble()
        }

        private fun flag(): Boolean {
            skipSeparators()
            require(at < text.length && text[at] in "01") { "flag" }
            return text[at++] == '1'
        }

        private fun point(relative: Boolean): Point {
            val px = number()
            val py = number()
            return if (relative) Point(x + px, y + py) else Point(px, py)
        }

        private fun emit(op: PathOp, endX: Double, endY: Double, cx: Double = endX, cy: Double = endY, kind: Char) {
            ops.add(op)
            x = endX
            y = endY
            controlX = cx
            controlY = cy
            last = kind
        }

        fun move(relative: Boolean): Boolean {
            val p = point(relative)
            startX = p.x
            startY = p.y
            emit(PathOp.Move(p.x, p.y), p.x, p.y, kind = 'M')
            return true
        }

        fun line(relative: Boolean): Boolean {
            val p = point(relative)
            emit(PathOp.Line(p.x, p.y), p.x, p.y, kind = 'L')
            return true
        }

        fun horizontal(relative: Boolean): Boolean {
            val nx = number() + if (relative) x else 0.0
            emit(PathOp.Line(nx, y), nx, y, kind = 'L')
            return true
        }

        fun vertical(relative: Boolean): Boolean {
            val ny = number() + if (relative) y else 0.0
            emit(PathOp.Line(x, ny), x, ny, kind = 'L')
            return true
        }

        fun cubic(relative: Boolean): Boolean {
            val c1 = point(relative)
            val c2 = point(relative)
            val p = point(relative)
            emit(PathOp.Cubic(c1.x, c1.y, c2.x, c2.y, p.x, p.y), p.x, p.y, c2.x, c2.y, 'C')
            return true
        }

        fun smoothCubic(relative: Boolean): Boolean {
            val c1 = if (last == 'C') Point(2 * x - controlX, 2 * y - controlY) else Point(x, y)
            val c2 = point(relative)
            val p = point(relative)
            emit(PathOp.Cubic(c1.x, c1.y, c2.x, c2.y, p.x, p.y), p.x, p.y, c2.x, c2.y, 'C')
            return true
        }

        fun quad(relative: Boolean): Boolean {
            val c = point(relative)
            val p = point(relative)
            emit(PathOp.Quad(c.x, c.y, p.x, p.y), p.x, p.y, c.x, c.y, 'Q')
            return true
        }

        fun smoothQuad(relative: Boolean): Boolean {
            val c = if (last == 'Q') Point(2 * x - controlX, 2 * y - controlY) else Point(x, y)
            val p = point(relative)
            emit(PathOp.Quad(c.x, c.y, p.x, p.y), p.x, p.y, c.x, c.y, 'Q')
            return true
        }

        fun arc(relative: Boolean): Boolean {
            val rx = abs(number())
            val ry = abs(number())
            val rotation = number()
            val large = flag()
            val sweep = flag()
            val p = point(relative)
            val curves = arcToCubics(x, y, rx, ry, rotation, large, sweep, p.x, p.y)
            curves.forEach { ops.add(it) }
            x = p.x
            y = p.y
            controlX = x
            controlY = y
            last = 'A'
            return true
        }

        fun close(relative: Boolean): Boolean {
            ops.add(PathOp.Close)
            x = startX
            y = startY
            last = 'Z'
            return true
        }

        companion object {
            val NUMBER = Regex("[+-]?(\\d+\\.?\\d*|\\.\\d+)([eE][+-]?\\d+)?")
            val HANDLERS: Map<Char, (Parser, Boolean) -> Boolean> = mapOf(
                'M' to Parser::move, 'L' to Parser::line, 'H' to Parser::horizontal, 'V' to Parser::vertical,
                'C' to Parser::cubic, 'S' to Parser::smoothCubic, 'Q' to Parser::quad, 'T' to Parser::smoothQuad,
                'A' to Parser::arc, 'Z' to Parser::close,
            )
        }
    }

    /** An elliptical arc as cubic Béziers (SVG 1.1, appendix F.6.5 and F.6.6). */
    fun arcToCubics(
        x1: Double, y1: Double, rxIn: Double, ryIn: Double, rotation: Double,
        large: Boolean, sweep: Boolean, x2: Double, y2: Double,
    ): List<PathOp> {
        if (rxIn == 0.0 || ryIn == 0.0 || (x1 == x2 && y1 == y2)) return listOf(PathOp.Line(x2, y2))
        val phi = rotation * PI / 180
        val cosPhi = cos(phi)
        val sinPhi = sin(phi)
        val dx = (x1 - x2) / 2
        val dy = (y1 - y2) / 2
        val px = cosPhi * dx + sinPhi * dy
        val py = -sinPhi * dx + cosPhi * dy
        var rx = rxIn
        var ry = ryIn
        val lambda = px * px / (rx * rx) + py * py / (ry * ry)
        if (lambda > 1) {
            rx *= sqrt(lambda)
            ry *= sqrt(lambda)
        }
        val numerator = rx * rx * ry * ry - rx * rx * py * py - ry * ry * px * px
        val denominator = rx * rx * py * py + ry * ry * px * px
        val factor = sqrt(maxOf(0.0, numerator / denominator)) * if (large == sweep) -1 else 1
        val cxp = factor * rx * py / ry
        val cyp = -factor * ry * px / rx
        val cx = cosPhi * cxp - sinPhi * cyp + (x1 + x2) / 2
        val cy = sinPhi * cxp + cosPhi * cyp + (y1 + y2) / 2
        val start = angle(1.0, 0.0, (px - cxp) / rx, (py - cyp) / ry)
        var delta = angle((px - cxp) / rx, (py - cyp) / ry, (-px - cxp) / rx, (-py - cyp) / ry)
        if (!sweep && delta > 0) delta -= 2 * PI
        if (sweep && delta < 0) delta += 2 * PI
        val segments = ceil(abs(delta) / (PI / 2)).toInt().coerceAtLeast(1)
        val step = delta / segments
        val k = 4.0 / 3.0 * tan(step / 4)
        val out = mutableListOf<PathOp>()
        var theta = start
        fun on(t: Double) = Point(cx + rx * cos(t) * cosPhi - ry * sin(t) * sinPhi, cy + rx * cos(t) * sinPhi + ry * sin(t) * cosPhi)
        fun derivative(t: Double) = Point(-rx * sin(t) * cosPhi - ry * cos(t) * sinPhi, -rx * sin(t) * sinPhi + ry * cos(t) * cosPhi)
        repeat(segments) { i ->
            val next = theta + step
            val p0 = on(theta)
            val p3 = if (i == segments - 1) Point(x2, y2) else on(next)
            val d0 = derivative(theta)
            val d3 = derivative(next)
            out.add(PathOp.Cubic(p0.x + k * d0.x, p0.y + k * d0.y, p3.x - k * d3.x, p3.y - k * d3.y, p3.x, p3.y))
            theta = next
        }
        return out
    }

    private fun angle(ux: Double, uy: Double, vx: Double, vy: Double): Double {
        val dot = ux * vx + uy * vy
        val length = sqrt(ux * ux + uy * uy) * sqrt(vx * vx + vy * vy)
        val value = acos((dot / length).coerceIn(-1.0, 1.0))
        return if (ux * vy - uy * vx < 0) -value else value
    }
}

/** transform="..." lists. */
object SvgTransform {
    private val ITEM = Regex("(matrix|translate|scale|rotate|skewX|skewY)\\s*\\(([^)]*)\\)")
    private val SEPARATOR = Regex("[\\s,]+")

    private val BUILDERS: Map<String, (List<Double>) -> Matrix?> = mapOf(
        "matrix" to { v -> if (v.size == 6) Matrix(v[0], v[1], v[2], v[3], v[4], v[5]) else null },
        "translate" to { v -> v.getOrNull(0)?.let { Matrix.translate(it, v.getOrElse(1) { 0.0 }) } },
        "scale" to { v -> v.getOrNull(0)?.let { sx -> Matrix.scale(sx, v.getOrElse(1) { sx }) } },
        "rotate" to { v -> v.getOrNull(0)?.let { rotateAbout(it, v.getOrElse(1) { 0.0 }, v.getOrElse(2) { 0.0 }) } },
        "skewX" to { v -> v.getOrNull(0)?.let { Matrix.skewX(it) } },
        "skewY" to { v -> v.getOrNull(0)?.let { Matrix.skewY(it) } },
    )

    fun parse(text: String?): Matrix {
        if (text.isNullOrBlank()) return Matrix.IDENTITY
        return ITEM.findAll(text).fold(Matrix.IDENTITY) { acc, match ->
            val values = match.groupValues[2].trim().split(SEPARATOR).mapNotNull { it.toDoubleOrNull() }
            acc * (BUILDERS.getValue(match.groupValues[1])(values) ?: Matrix.IDENTITY)
        }
    }

    private fun rotateAbout(degrees: Double, cx: Double, cy: Double) =
        Matrix.translate(cx, cy) * Matrix.rotate(degrees) * Matrix.translate(-cx, -cy)
}

/** Colors as 0xAARRGGBB. */
object SvgColor {
    private val NAMED = mapOf(
        "black" to 0x000000, "white" to 0xFFFFFF, "red" to 0xFF0000, "green" to 0x008000, "blue" to 0x0000FF,
        "yellow" to 0xFFFF00, "cyan" to 0x00FFFF, "aqua" to 0x00FFFF, "magenta" to 0xFF00FF, "fuchsia" to 0xFF00FF,
        "gray" to 0x808080, "grey" to 0x808080, "silver" to 0xC0C0C0, "maroon" to 0x800000, "olive" to 0x808000,
        "lime" to 0x00FF00, "navy" to 0x000080, "purple" to 0x800080, "teal" to 0x008080, "orange" to 0xFFA500,
        "darkgray" to 0xA9A9A9, "darkgrey" to 0xA9A9A9, "lightgray" to 0xD3D3D3, "lightgrey" to 0xD3D3D3,
        "brown" to 0xA52A2A, "pink" to 0xFFC0CB, "gold" to 0xFFD700, "currentcolor" to 0x000000,
    )
    private val RGB = Regex("rgba?\\(([^)]*)\\)")

    fun parse(text: String?): Int? {
        val value = text?.trim()?.lowercase() ?: return null
        val rgb = when {
            value.startsWith("#") -> hex(value.substring(1))
            value.startsWith("rgb") -> functional(value)
            else -> NAMED[value]
        } ?: return null
        return (0xFF shl 24) or rgb
    }

    private fun hex(digits: String): Int? = when (digits.length) {
        3 -> digits.map { "$it$it" }.joinToString("").toIntOrNull(16)
        6 -> digits.toIntOrNull(16)
        else -> null
    }

    private fun functional(value: String): Int? {
        val parts = RGB.find(value)?.groupValues?.get(1)?.split(',')?.map { it.trim() } ?: return null
        if (parts.size < 3) return null
        val channels = parts.take(3).map { part ->
            val number = part.removeSuffix("%").toDoubleOrNull() ?: return null
            (if (part.endsWith("%")) number * 2.55 else number).toInt().coerceIn(0, 255)
        }
        return (channels[0] shl 16) or (channels[1] shl 8) or channels[2]
    }
}
