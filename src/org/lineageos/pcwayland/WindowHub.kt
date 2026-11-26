package org.lineageos.pcwayland

import android.app.ActivityOptions
import android.content.Context
import android.content.Intent
import android.graphics.Rect
import android.os.Handler
import android.os.Looper
import android.view.WindowManager
import org.lineageos.pcwayland.core.WindowPlacement
import org.lineageos.pcwayland.core.WindowRequest

/**
 * Every Linux window the compositor maps, and the Activity showing it. Each xdg_toplevel gets its own
 * task (multi-instance WindowActivity in desktop windowing's freeform mode, with Android's caption). A
 * window that draws its own title bar gets SelfDecoratedWindowActivity: resize edges, no caption.
 */
class WindowHub(private val context: Context) : NativeCompositor.Listener {
    data class Record(
        var title: String,
        var appId: String,
        val width: Int,
        val height: Int,
        val isSelfDecorated: Boolean,
        var activity: WindowActivity? = null,
    )

    /** The Activity a window opens in, and the height of the caption Android draws above it. */
    private data class Frame(val activity: Class<out WindowActivity>, val captionDp: Int)

    private val records = mutableMapOf<Int, Record>()
    private val main = Handler(Looper.getMainLooper())

    fun recordOf(window: Int): Record? = records[window]

    fun attach(window: Int, activity: WindowActivity) {
        records[window]?.activity = activity
    }

    fun detach(window: Int, activity: WindowActivity) {
        val record = records[window] ?: return
        if (record.activity === activity) record.activity = null
    }

    /** The close button: the app decides (it may ask to save); a window it keeps comes back. */
    fun onClosedByUser(window: Int) {
        NativeCompositor.nativeClose(window)
        main.postDelayed({
            val record = records[window]
            if (WindowPlacement.shouldReopen(isClosedByUser = true, isStillMapped = record != null && record.activity == null)) {
                open(window, record!!)
            }
        }, REOPEN_DELAY_MS)
    }

    override fun onWindowMapped(window: Int, title: String, appId: String, parent: Int, width: Int, height: Int, isSelfDecorated: Boolean) {
        val record = Record(title, appId, width, height, isSelfDecorated)
        records[window] = record
        open(window, record)
    }

    override fun onWindowChanged(window: Int, title: String, appId: String) {
        val record = records[window] ?: return
        record.title = title
        record.appId = appId
        record.activity?.updateTaskDescription()
    }

    override fun onWindowUnmapped(window: Int) {
        records.remove(window)?.activity?.finishByClient()
    }

    override fun onWindowRequest(window: Int, request: WindowRequest) {
        records[window]?.activity?.onClientRequest(request)
    }

    override fun onWindowDrag(window: Int, edges: Int) {
        records[window]?.activity?.startDrag(edges)
    }

    override fun onCursor(window: Int, pixels: IntArray?, width: Int, height: Int, hotX: Int, hotY: Int, scale: Int) {
        records[window]?.activity?.view?.setCursor(pixels, width, height, hotX, hotY, scale)
    }

    override fun onPointerLock(window: Int, isLocked: Boolean) {
        records[window]?.activity?.view?.setPointerLocked(isLocked)
    }

    private fun open(window: Int, record: Record) {
        val metrics = context.getSystemService(WindowManager::class.java).maximumWindowMetrics.bounds
        val density = context.resources.displayMetrics.density.toDouble()
        val frame = FRAMES.getValue(record.isSelfDecorated)
        val caption = (frame.captionDp * density).toInt()
        val b = WindowPlacement.launchBounds(record.width, record.height, density, metrics.width(), metrics.height(), caption)
        val options = ActivityOptions.makeBasic().setLaunchBounds(Rect(b.left, b.top, b.right, b.bottom))
        val intent = Intent(context, frame.activity)
            .putExtra(WindowActivity.EXTRA_WINDOW, window)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_MULTIPLE_TASK or Intent.FLAG_ACTIVITY_NEW_DOCUMENT)
        context.startActivity(intent, options.toBundle())
    }

    companion object {
        private const val REOPEN_DELAY_MS = 1500L
        private val FRAMES = mapOf(
            false to Frame(WindowActivity::class.java, captionDp = 40),
            // The client's own title bar is part of its pixels: the content starts at the task's top.
            true to Frame(SelfDecoratedWindowActivity::class.java, captionDp = 0),
        )
    }
}
