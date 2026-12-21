package org.lineageos.pcwayland

import android.app.Activity
import android.content.ClipData
import android.content.ClipDescription
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Point
import android.graphics.RectF
import android.net.Uri
import android.provider.DocumentsContract
import android.util.Log
import android.view.DragEvent
import android.view.View
import org.lineageos.pcwayland.core.DragIcon
import org.lineageos.pcwayland.core.DragOffer
import org.lineageos.pcwayland.core.FileUris
import java.util.concurrent.Executors

/**
 * A Linux window as a target of Android's drag and drop (README, "Drag and drop"). Every Linux window listens:
 * where the drag is goes to the compositor, which tells the Linux app under it. A drag of an Android app
 * offers its text and its files; a drag a Linux app started (see [LinuxDragSource]) is carried by the
 * compositor, which already has the app's own data.
 *
 * The drop and the end of the drag go through one worker, so that the end never overtakes the drop: reading
 * the dropped files can take a while.
 */
class LinuxDragTarget(private val window: Int, private val activity: Activity, private val homeOf: () -> String) :
    View.OnDragListener {
    private val handlers: Map<Int, (DragEvent) -> Boolean> = mapOf(
        DragEvent.ACTION_DRAG_STARTED to ::onStarted,
        DragEvent.ACTION_DRAG_ENTERED to ::onOver,
        DragEvent.ACTION_DRAG_LOCATION to ::onOver,
        DragEvent.ACTION_DRAG_EXITED to ::onExited,
        DragEvent.ACTION_DROP to ::onDrop,
        DragEvent.ACTION_DRAG_ENDED to ::onEnded,
    )

    // The drag lends its URIs (a file manager's drag): only ACTION_DRAG_STARTED carries its flags.
    private var hasUris = false

    override fun onDrag(view: View, event: DragEvent): Boolean = handlers[event.action]?.invoke(event) ?: false

    private fun onStarted(event: DragEvent): Boolean {
        hasUris = event.dragFlags and View.DRAG_FLAG_GLOBAL_URI_READ != 0
        return isOwn(event) || typesOf(event).isNotEmpty()
    }

    private fun onOver(event: DragEvent): Boolean {
        NativeCompositor.sendDragOver(window, event.x, event.y, typesOf(event))
        return true
    }

    private fun onExited(event: DragEvent): Boolean {
        NativeCompositor.nativeDragLeave()
        return true
    }

    private fun onEnded(event: DragEvent): Boolean {
        val isDropped = event.result
        worker.execute { NativeCompositor.nativeDragEnd(isDropped) }
        return true
    }

    private fun onDrop(event: DragEvent): Boolean {
        val x = event.x
        val y = event.y
        if (isOwn(event)) {
            worker.execute { NativeCompositor.sendDragDrop(window, x, y, null, null) }
            return true
        }
        val clip = event.clipData ?: return false
        val permissions = activity.requestDragAndDropPermissions(event)
        val home = homeOf()
        worker.execute {
            val paths = pathsOf(clip, home)
            permissions?.release()
            val text = DragOffer.textOf(itemTextsOf(clip), paths)?.encodeToByteArray()
            val uriList = paths.takeIf { it.isNotEmpty() }?.let { FileUris.uriListOf(it).encodeToByteArray() }
            NativeCompositor.sendDragDrop(window, x, y, text, uriList)
        }
        return true
    }

    private fun isOwn(event: DragEvent) = event.localState === LinuxDragSource.LOCAL

    private fun typesOf(event: DragEvent): List<String> {
        if (isOwn(event)) return emptyList()
        val description = event.clipDescription ?: return emptyList()
        return DragOffer.waylandTypesOf((0 until description.mimeTypeCount).map(description::getMimeType), hasUris)
    }

    private fun itemTextsOf(clip: ClipData): List<String> =
        (0 until clip.itemCount).mapNotNull { clip.getItemAt(it).takeIf { item -> item.uri == null }?.text?.toString() }

    // The files go where the Linux app can read them: a file of the storage stays, anything else is copied in.
    private fun pathsOf(clip: ClipData, home: String): List<String> {
        val files = FileBridge(activity.applicationContext)
        return (0 until clip.itemCount).mapNotNull { clip.getItemAt(it).uri }.mapNotNull { files.containerPathOf(it, home) }
    }

    private companion object {
        val worker = Executors.newSingleThreadExecutor()
    }
}

/**
 * The Android drag of what a Linux app drags. The text and the files it gave go into the drag's clip, so an
 * Android app can take the drop; the files of the shared home are served by [OpenProvider] (any app reads them).
 */
object LinuxDragSource {
    /** The local state of the drags started here: the Linux windows know a drag of their own kind. */
    val LOCAL = Any()

    private const val TAG = "PcWayland"
    private const val STORAGE_AUTHORITY = "com.android.externalstorage.documents"
    private const val LABEL = "Linux app"
    private const val LINUX_TYPE = "application/x-pc-linux-drag"
    private const val SHADOW_DP = 48
    private const val MAX_LABEL = 40
    private val worker = Executors.newSingleThreadExecutor()

    /**
     * Starts the drag from [view] (the mouse button is still down); tells the compositor when it cannot. The shadow
     * is [icon], the surface the app drew for the drag, else a tag with what is dragged. It is Android's drag
     * shadow over every window, Linux ones included, so it follows the pointer wherever the drag goes.
     */
    fun start(context: Context, view: View, text: ByteArray?, uriList: ByteArray?, icon: DragIcon? = null) {
        worker.execute {
            val shares = sharesOf(context, uriList)
            view.post {
                val label = labelOf(context, text, shares)
                val clip = clipOf(label, text, shares)
                val flags = View.DRAG_FLAG_GLOBAL or View.DRAG_FLAG_GLOBAL_URI_READ
                val shadow = icon?.takeIf { it.isUsable }?.let(::LinuxIconShadow) ?: LinuxDragShadow(context, label)
                val isStarted = view.startDragAndDrop(clip, shadow, LOCAL, flags)
                if (!isStarted) NativeCompositor.nativeDragFailed()
            }
        }
    }

    private data class Share(val uri: Uri, val name: String, val type: String)

    // The files of the list that are in the storage, as links any app can open.
    private fun sharesOf(context: Context, uriList: ByteArray?): List<Share> {
        val paths = uriList?.let { FileUris.pathsOf(it.decodeToString()) }.orEmpty()
        return paths.mapNotNull { path ->
            val inside = FileUris.storagePathOf(path) ?: return@mapNotNull null
            val document = DocumentsContract.buildDocumentUri(STORAGE_AUTHORITY, "primary:$inside")
            val type = runCatching { context.contentResolver.getType(document) }.getOrNull()
            if (type == null || type == DocumentsContract.Document.MIME_TYPE_DIR) return@mapNotNull null
            val name = inside.substringAfterLast('/')
            Share(OpenProvider.share(document, name, type), name, type)
        }.also { if (paths.isNotEmpty() && it.isEmpty()) Log.i(TAG, "drag: no file of the list is in the storage") }
    }

    private fun clipOf(label: String, text: ByteArray?, shares: List<Share>): ClipData {
        val types = listOfNotNull("text/plain".takeIf { text != null }) + shares.map { it.type }
        val description = ClipDescription(LABEL, types.distinct().ifEmpty { listOf(LINUX_TYPE) }.toTypedArray())
        val items = listOfNotNull(text?.let { ClipData.Item(it.decodeToString()) }) + shares.map { ClipData.Item(it.uri) }
        val clip = ClipData(description, items.firstOrNull() ?: ClipData.Item(label))
        items.drop(1).forEach(clip::addItem)
        return clip
    }

    private fun labelOf(context: Context, text: ByteArray?, shares: List<Share>): String = when {
        shares.size > 1 -> "${shares.first().name} +${shares.size - 1}"
        shares.size == 1 -> shares.first().name
        text != null -> text.decodeToString().lineSequence().firstOrNull().orEmpty().take(MAX_LABEL)
        else -> context.getString(R.string.drag_default_label)
    }.ifEmpty { context.getString(R.string.drag_default_label) }

    // The app's own icon: its buffer scaled to the size the app drew it at on this display.
    private class LinuxIconShadow(private val icon: DragIcon) : View.DragShadowBuilder() {
        private val bitmap = Bitmap.createBitmap(icon.pixels, icon.width, icon.height, Bitmap.Config.ARGB_8888)
        private val paint = Paint(Paint.FILTER_BITMAP_FLAG)

        override fun onProvideShadowMetrics(size: Point, touch: Point) {
            size.set(icon.shadowWidth, icon.shadowHeight)
            touch.set(icon.touchX, icon.touchY)
        }

        override fun onDrawShadow(canvas: Canvas) {
            canvas.drawBitmap(bitmap, null, RectF(0f, 0f, icon.shadowWidth.toFloat(), icon.shadowHeight.toFloat()), paint)
        }
    }

    // A small rounded tag under the pointer with what is dragged.
    private class LinuxDragShadow(context: Context, private val label: String) : View.DragShadowBuilder() {
        private val density = context.resources.displayMetrics.density
        private val height = (SHADOW_DP * density).toInt()
        private val padding = 12 * density
        private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = 14 * density
        }
        private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.argb(0xe0, 0x30, 0x30, 0x30) }
        private val width = (text.measureText(label) + 2 * padding).toInt()

        override fun onProvideShadowMetrics(size: Point, touch: Point) {
            size.set(width, height)
            touch.set(width / 2, height / 2)
        }

        override fun onDrawShadow(canvas: Canvas) {
            canvas.drawRoundRect(RectF(0f, 0f, width.toFloat(), height.toFloat()), 8 * density, 8 * density, fill)
            canvas.drawText(label, padding, height / 2f - (text.ascent() + text.descent()) / 2f, text)
        }
    }
}
