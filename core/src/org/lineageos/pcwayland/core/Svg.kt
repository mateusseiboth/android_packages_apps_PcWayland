package org.lineageos.pcwayland.core

import org.w3c.dom.Element
import java.io.ByteArrayInputStream
import javax.xml.XMLConstants
import javax.xml.parsers.DocumentBuilderFactory
import kotlin.math.roundToInt

data class GradientStop(val offset: Double, val color: Int)

/** How a shape is filled or stroked. Gradient coordinates are user space, or 0..1 of the shape's box. */
sealed interface SvgFill {
    data class Solid(val color: Int) : SvgFill
    data class Linear(
        val x1: Double, val y1: Double, val x2: Double, val y2: Double,
        val stops: List<GradientStop>, val transform: Matrix, val isBoundingBox: Boolean,
    ) : SvgFill
    data class Radial(
        val cx: Double, val cy: Double, val r: Double, val fx: Double, val fy: Double,
        val stops: List<GradientStop>, val transform: Matrix, val isBoundingBox: Boolean,
    ) : SvgFill
}

data class SvgShape(
    val ops: List<PathOp>,
    val transform: Matrix,
    val fill: SvgFill?,
    val stroke: SvgFill?,
    val strokeWidth: Double,
    val isEvenOdd: Boolean,
    val opacity: Double,
    val lineCap: String,
    val lineJoin: String,
)

data class SvgImage(val viewBox: Box, val shapes: List<SvgShape>)

/**
 * The SVG an app icon needs: shapes (path, rect, circle, ellipse, line, polyline, polygon), groups,
 * transforms, fill and stroke with opacity, linear and radial gradients (with href). What degrades: group
 * opacity is multiplied into each shape (no layer), use/clipPath/mask/filter/text/pattern are skipped.
 */
object Svg {
    fun parse(text: String): SvgImage? = runCatching { parseOrThrow(text) }.getOrNull()

    private fun parseOrThrow(text: String): SvgImage? {
        val root = documentOf(text).documentElement
        if (root.localNameOf() != "svg") return null
        val gradients = GradientTable(root)
        val shapes = mutableListOf<SvgShape>()
        Walker(gradients, shapes).walkChildren(root, Style.ROOT, Matrix.IDENTITY, 1.0)
        return SvgImage(viewBoxOf(root), shapes)
    }

    private fun documentOf(text: String) = DocumentBuilderFactory.newInstance().apply {
        isNamespaceAware = true
        isExpandEntityReferences = false
        runCatching { setFeature(XMLConstants.FEATURE_SECURE_PROCESSING, true) }
        runCatching { setFeature("http://apache.org/xml/features/disallow-doctype-decl", true) }
    }.newDocumentBuilder().apply { setErrorHandler(null) }.parse(ByteArrayInputStream(text.toByteArray()))

    private fun viewBoxOf(root: Element): Box {
        val numbers = root.getAttribute("viewBox").trim().split(Regex("[\\s,]+")).mapNotNull { it.toDoubleOrNull() }
        if (numbers.size == 4) return Box(numbers[0], numbers[1], numbers[2], numbers[3])
        return Box(0.0, 0.0, length(root.getAttribute("width")) ?: 48.0, length(root.getAttribute("height")) ?: 48.0)
    }

    internal fun length(text: String?): Double? =
        text?.trim()?.removeSuffix("px")?.takeIf { it.isNotEmpty() }?.toDoubleOrNull()

    internal fun Element.localNameOf(): String = localName ?: tagName.substringAfter(':')

    /** Inherited presentation properties. */
    private data class Style(
        val fill: String, val stroke: String, val strokeWidth: Double, val fillOpacity: Double, val strokeOpacity: Double,
        val isEvenOdd: Boolean, val lineCap: String, val lineJoin: String,
    ) {
        companion object {
            val ROOT = Style("black", "none", 1.0, 1.0, 1.0, false, "butt", "miter")
        }
    }

    private class Walker(private val gradients: GradientTable, private val out: MutableList<SvgShape>) {
        fun walkChildren(parent: Element, style: Style, transform: Matrix, opacity: Double) {
            val children = parent.childNodes
            for (i in 0 until children.length) {
                val child = children.item(i) as? Element ?: continue
                walk(child, style, transform, opacity)
            }
        }

        private fun walk(element: Element, inherited: Style, parentTransform: Matrix, parentOpacity: Double) {
            val properties = propertiesOf(element)
            if (properties["display"] == "none") return
            val name = element.localNameOf()
            if (name in SKIPPED) return
            val style = styleOf(properties, inherited)
            val transform = parentTransform * SvgTransform.parse(element.getAttribute("transform"))
            val opacity = parentOpacity * (properties["opacity"]?.toDoubleOrNull() ?: 1.0)
            if (name == "g" || name == "svg" || name == "a") return walkChildren(element, style, transform, opacity)
            val ops = SHAPES[name]?.invoke(element) ?: return
            if (ops.isEmpty()) return
            out.add(
                SvgShape(
                    ops, transform,
                    gradients.paintOf(style.fill, style.fillOpacity),
                    gradients.paintOf(style.stroke, style.strokeOpacity),
                    style.strokeWidth, style.isEvenOdd, opacity, style.lineCap, style.lineJoin,
                ),
            )
        }

        private fun styleOf(p: Map<String, String>, s: Style) = Style(
            p["fill"] ?: s.fill,
            p["stroke"] ?: s.stroke,
            p["stroke-width"]?.let { length(it) } ?: s.strokeWidth,
            p["fill-opacity"]?.toDoubleOrNull() ?: s.fillOpacity,
            p["stroke-opacity"]?.toDoubleOrNull() ?: s.strokeOpacity,
            p["fill-rule"]?.let { it == "evenodd" } ?: s.isEvenOdd,
            p["stroke-linecap"] ?: s.lineCap,
            p["stroke-linejoin"] ?: s.lineJoin,
        )

        companion object {
            val SKIPPED = setOf("defs", "linearGradient", "radialGradient", "clipPath", "mask", "filter", "pattern",
                "symbol", "metadata", "title", "desc", "style", "text", "use", "image", "marker")
        }
    }

    /** Attributes, then style="..." over them (CSS wins over presentation attributes). */
    internal fun propertiesOf(element: Element): Map<String, String> {
        val out = mutableMapOf<String, String>()
        val attributes = element.attributes
        for (i in 0 until attributes.length) {
            val attribute = attributes.item(i)
            out[attribute.localName ?: attribute.nodeName] = attribute.nodeValue.trim()
        }
        element.getAttribute("style").split(';').forEach { declaration ->
            val key = declaration.substringBefore(':', "").trim()
            if (key.isNotEmpty()) out[key] = declaration.substringAfter(':').trim()
        }
        return out
    }

    private fun number(e: Element, name: String, fallback: Double = 0.0) = length(e.getAttribute(name)) ?: fallback

    private fun points(e: Element): List<Point> =
        e.getAttribute("points").trim().split(Regex("[\\s,]+")).mapNotNull { it.toDoubleOrNull() }
            .chunked(2).filter { it.size == 2 }.map { Point(it[0], it[1]) }

    private fun polyline(e: Element, isClosed: Boolean): List<PathOp> {
        val list = points(e)
        if (list.isEmpty()) return emptyList()
        val ops = mutableListOf<PathOp>(PathOp.Move(list[0].x, list[0].y))
        list.drop(1).forEach { ops.add(PathOp.Line(it.x, it.y)) }
        if (isClosed) ops.add(PathOp.Close)
        return ops
    }

    private fun ellipse(cx: Double, cy: Double, rx: Double, ry: Double): List<PathOp> {
        if (rx <= 0 || ry <= 0) return emptyList()
        return listOf(PathOp.Move(cx + rx, cy)) +
            SvgPath.arcToCubics(cx + rx, cy, rx, ry, 0.0, false, true, cx - rx, cy) +
            SvgPath.arcToCubics(cx - rx, cy, rx, ry, 0.0, false, true, cx + rx, cy) + PathOp.Close
    }

    private fun rect(e: Element): List<PathOp> {
        val x = number(e, "x")
        val y = number(e, "y")
        val w = number(e, "width")
        val h = number(e, "height")
        if (w <= 0 || h <= 0) return emptyList()
        val rxGiven = length(e.getAttribute("rx"))
        val ryGiven = length(e.getAttribute("ry"))
        val rx = (rxGiven ?: ryGiven ?: 0.0).coerceAtMost(w / 2)
        val ry = (ryGiven ?: rxGiven ?: 0.0).coerceAtMost(h / 2)
        if (rx <= 0 || ry <= 0) {
            return listOf(PathOp.Move(x, y), PathOp.Line(x + w, y), PathOp.Line(x + w, y + h), PathOp.Line(x, y + h), PathOp.Close)
        }
        return listOf(PathOp.Move(x + rx, y), PathOp.Line(x + w - rx, y)) +
            SvgPath.arcToCubics(x + w - rx, y, rx, ry, 0.0, false, true, x + w, y + ry) +
            PathOp.Line(x + w, y + h - ry) +
            SvgPath.arcToCubics(x + w, y + h - ry, rx, ry, 0.0, false, true, x + w - rx, y + h) +
            PathOp.Line(x + rx, y + h) +
            SvgPath.arcToCubics(x + rx, y + h, rx, ry, 0.0, false, true, x, y + h - ry) +
            PathOp.Line(x, y + ry) +
            SvgPath.arcToCubics(x, y + ry, rx, ry, 0.0, false, true, x + rx, y) + PathOp.Close
    }

    private val SHAPES: Map<String, (Element) -> List<PathOp>> = mapOf(
        "path" to { e -> SvgPath.parse(e.getAttribute("d")) },
        "rect" to ::rect,
        "circle" to { e -> number(e, "r").let { r -> ellipse(number(e, "cx"), number(e, "cy"), r, r) } },
        "ellipse" to { e -> ellipse(number(e, "cx"), number(e, "cy"), number(e, "rx"), number(e, "ry")) },
        "line" to { e -> listOf(PathOp.Move(number(e, "x1"), number(e, "y1")), PathOp.Line(number(e, "x2"), number(e, "y2"))) },
        "polyline" to { e -> polyline(e, false) },
        "polygon" to { e -> polyline(e, true) },
    )

    internal fun withOpacity(color: Int, opacity: Double): Int {
        val alpha = ((color ushr 24) * opacity.coerceIn(0.0, 1.0)).roundToInt()
        return (alpha shl 24) or (color and 0xFFFFFF)
    }
}

/** linearGradient and radialGradient by id, with href inheritance of stops and attributes. */
internal class GradientTable(root: Element) {
    private val elements = mutableMapOf<String, Element>()

    init {
        collect(root)
    }

    private fun collect(element: Element) {
        val name = with(Svg) { element.localNameOf() }
        if ((name == "linearGradient" || name == "radialGradient") && element.getAttribute("id").isNotEmpty()) {
            elements[element.getAttribute("id")] = element
        }
        val children = element.childNodes
        for (i in 0 until children.length) (children.item(i) as? Element)?.let(::collect)
    }

    fun paintOf(value: String, opacity: Double): SvgFill? {
        if (value.startsWith("url(")) return gradientOf(value.substringAfter("#").substringBefore(")").trim(), opacity)
        val color = SvgColor.parse(value) ?: return null
        return SvgFill.Solid(Svg.withOpacity(color, opacity))
    }

    private fun chainOf(id: String): List<Element> {
        val chain = mutableListOf<Element>()
        var next: Element? = elements[id]
        while (next != null && next !in chain && chain.size < 8) {
            chain.add(next)
            val href = next.getAttributeNS(XLINK, "href").ifEmpty { next.getAttribute("href") }
            next = elements[href.removePrefix("#")]
        }
        return chain
    }

    private fun attribute(chain: List<Element>, name: String): String? =
        chain.firstNotNullOfOrNull { e -> e.getAttribute(name).takeIf { it.isNotEmpty() } }

    private fun coordinate(chain: List<Element>, name: String, fallback: Double): Double {
        val text = attribute(chain, name) ?: return fallback
        return if (text.endsWith("%")) (text.removeSuffix("%").toDoubleOrNull() ?: 0.0) / 100 else Svg.length(text) ?: fallback
    }

    private fun gradientOf(id: String, opacity: Double): SvgFill? {
        val chain = chainOf(id)
        val first = chain.firstOrNull() ?: return null
        val stops = stopsOf(chain, opacity)
        if (stops.isEmpty()) return null
        if (stops.size == 1) return SvgFill.Solid(stops[0].color)
        val isBox = attribute(chain, "gradientUnits") != "userSpaceOnUse"
        val transform = SvgTransform.parse(attribute(chain, "gradientTransform"))
        if (with(Svg) { first.localNameOf() } == "linearGradient") {
            return SvgFill.Linear(
                coordinate(chain, "x1", 0.0), coordinate(chain, "y1", 0.0),
                coordinate(chain, "x2", if (isBox) 1.0 else 0.0), coordinate(chain, "y2", 0.0),
                stops, transform, isBox,
            )
        }
        val cx = coordinate(chain, "cx", 0.5)
        val cy = coordinate(chain, "cy", 0.5)
        return SvgFill.Radial(cx, cy, coordinate(chain, "r", 0.5), coordinate(chain, "fx", cx), coordinate(chain, "fy", cy), stops, transform, isBox)
    }

    private fun stopsOf(chain: List<Element>, opacity: Double): List<GradientStop> {
        val owner = chain.firstOrNull { e -> (0 until e.childNodes.length).any { (e.childNodes.item(it) as? Element)?.let { c -> with(Svg) { c.localNameOf() } } == "stop" } }
            ?: return emptyList()
        var previous = 0.0
        return (0 until owner.childNodes.length).mapNotNull { owner.childNodes.item(it) as? Element }
            .filter { with(Svg) { it.localNameOf() } == "stop" }
            .map { stop ->
                val p = Svg.propertiesOf(stop)
                val offsetText = p["offset"] ?: "0"
                val raw = if (offsetText.endsWith("%")) (offsetText.removeSuffix("%").toDoubleOrNull() ?: 0.0) / 100 else offsetText.toDoubleOrNull() ?: 0.0
                previous = maxOf(previous, raw.coerceIn(0.0, 1.0))
                val color = SvgColor.parse(p["stop-color"] ?: "black") ?: 0xFF000000.toInt()
                GradientStop(previous, Svg.withOpacity(color, (p["stop-opacity"]?.toDoubleOrNull() ?: 1.0) * opacity))
            }
    }

    companion object {
        private const val XLINK = "http://www.w3.org/1999/xlink"
    }
}
