package org.lineageos.pcwayland

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RadialGradient
import android.graphics.RectF
import android.graphics.Shader
import org.lineageos.pcwayland.core.Matrix
import org.lineageos.pcwayland.core.PathOp
import org.lineageos.pcwayland.core.SvgFill
import org.lineageos.pcwayland.core.SvgImage
import org.lineageos.pcwayland.core.SvgShape
import kotlin.math.min
import android.graphics.Matrix as AndroidMatrix

/** Draws a parsed SVG (core/Svg.kt) into a square bitmap, the view box fitted and centered. */
object SvgRenderer {
    fun render(image: SvgImage, size: Int): Bitmap {
        val bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        val box = image.viewBox
        val scale = min(size / box.width, size / box.height)
        val fit = Matrix.translate((size - box.width * scale) / 2, (size - box.height * scale) / 2) *
            Matrix.scale(scale, scale) * Matrix.translate(-box.x, -box.y)
        for (shape in image.shapes) draw(canvas, shape, fit * shape.transform)
        return bitmap
    }

    private fun draw(canvas: Canvas, shape: SvgShape, transform: Matrix) {
        val path = pathOf(shape)
        val bounds = RectF().also { path.computeBounds(it, true) }
        canvas.save()
        canvas.concat(androidMatrixOf(transform))
        shape.fill?.let { canvas.drawPath(path, paintOf(it, shape, bounds, Paint.Style.FILL)) }
        if (shape.strokeWidth > 0) shape.stroke?.let { canvas.drawPath(path, paintOf(it, shape, bounds, Paint.Style.STROKE)) }
        canvas.restore()
    }

    private fun pathOf(shape: SvgShape): Path {
        val path = Path()
        path.fillType = if (shape.isEvenOdd) Path.FillType.EVEN_ODD else Path.FillType.WINDING
        for (op in shape.ops) {
            when (op) {
                is PathOp.Move -> path.moveTo(op.x.toFloat(), op.y.toFloat())
                is PathOp.Line -> path.lineTo(op.x.toFloat(), op.y.toFloat())
                is PathOp.Quad -> path.quadTo(op.x1.toFloat(), op.y1.toFloat(), op.x.toFloat(), op.y.toFloat())
                is PathOp.Cubic -> path.cubicTo(op.x1.toFloat(), op.y1.toFloat(), op.x2.toFloat(), op.y2.toFloat(), op.x.toFloat(), op.y.toFloat())
                PathOp.Close -> path.close()
            }
        }
        return path
    }

    private fun paintOf(fill: SvgFill, shape: SvgShape, bounds: RectF, style: Paint.Style): Paint =
        Paint(Paint.ANTI_ALIAS_FLAG).apply {
            this.style = style
            strokeWidth = shape.strokeWidth.toFloat()
            strokeCap = CAPS[shape.lineCap] ?: Paint.Cap.BUTT
            strokeJoin = JOINS[shape.lineJoin] ?: Paint.Join.MITER
            when (fill) {
                is SvgFill.Solid -> color = fill.color
                is SvgFill.Linear -> shader = linearOf(fill, bounds)
                is SvgFill.Radial -> shader = radialOf(fill, bounds)
            }
            alpha = (alpha * shape.opacity).toInt().coerceIn(0, 255)
        }

    private fun linearOf(g: SvgFill.Linear, bounds: RectF): Shader =
        LinearGradient(g.x1.toFloat(), g.y1.toFloat(), g.x2.toFloat(), g.y2.toFloat(), colors(g.stops), offsets(g.stops), Shader.TileMode.CLAMP)
            .also { it.setLocalMatrix(gradientMatrix(g.transform, g.isBoundingBox, bounds)) }

    // Android's RadialGradient has no separate focus: fx and fy are dropped.
    private fun radialOf(g: SvgFill.Radial, bounds: RectF): Shader =
        RadialGradient(g.cx.toFloat(), g.cy.toFloat(), g.r.toFloat().coerceAtLeast(1e-4f), colors(g.stops), offsets(g.stops), Shader.TileMode.CLAMP)
            .also { it.setLocalMatrix(gradientMatrix(g.transform, g.isBoundingBox, bounds)) }

    private fun gradientMatrix(transform: Matrix, isBoundingBox: Boolean, bounds: RectF): AndroidMatrix {
        val box = if (isBoundingBox) {
            Matrix.translate(bounds.left.toDouble(), bounds.top.toDouble()) * Matrix.scale(bounds.width().toDouble(), bounds.height().toDouble())
        } else {
            Matrix.IDENTITY
        }
        return androidMatrixOf(box * transform)
    }

    private fun colors(stops: List<org.lineageos.pcwayland.core.GradientStop>) = stops.map { it.color }.toIntArray()

    private fun offsets(stops: List<org.lineageos.pcwayland.core.GradientStop>) = stops.map { it.offset.toFloat() }.toFloatArray()

    private fun androidMatrixOf(m: Matrix) = AndroidMatrix().apply {
        setValues(floatArrayOf(m.a.toFloat(), m.c.toFloat(), m.e.toFloat(), m.b.toFloat(), m.d.toFloat(), m.f.toFloat(), 0f, 0f, 1f))
    }

    private val CAPS = mapOf("butt" to Paint.Cap.BUTT, "round" to Paint.Cap.ROUND, "square" to Paint.Cap.SQUARE)
    private val JOINS = mapOf("miter" to Paint.Join.MITER, "round" to Paint.Join.ROUND, "bevel" to Paint.Join.BEVEL)
}
