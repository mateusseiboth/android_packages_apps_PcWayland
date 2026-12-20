package org.lineageos.pcwayland

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.graphics.PixelFormat
import android.graphics.Point
import android.hardware.HardwareBuffer
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.Image
import android.media.ImageReader
import android.net.Uri
import android.os.Handler
import android.os.HandlerThread
import android.os.ParcelFileDescriptor
import android.system.Os
import android.system.OsConstants
import android.util.Log
import android.view.Display
import org.lineageos.pcwayland.core.Portal
import java.time.Duration
import java.util.concurrent.Callable
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

/**
 * One screen cast of a container (BRIDGE.md, "The cast socket"): display 0 mirrored into a private VirtualDisplay
 * (VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR, allowed to this app's CAPTURE_VIDEO_OUTPUT) whose ImageReader buffers go to
 * the container's pc-screencast over a socketpair: each buffer's dmabufs once, then the slot of every frame once
 * its GPU work is done. pc-screencast gives each slot back when its consumer is done with it; until then the
 * image stays open, so nothing draws into it. An ongoing notification says the screen is shared and stops it.
 * Everything but [start] and [stop] runs on the cast's own thread.
 */
class ScreenCastSession(
    private val context: Context,
    val container: String,
    private val label: String,
    private val onEnded: (ScreenCastSession) -> Unit,
) {
    /** The container's end of the cast socket and the mirror's size in pixels. */
    class Started(val socket: ParcelFileDescriptor, val width: Int, val height: Int)

    val serial = SERIALS.incrementAndGet()
    private val thread = HandlerThread("screencast-$serial").apply { start() }
    private val handler = Handler(thread.looper)
    private val displays = context.getSystemService(DisplayManager::class.java)
    private val notifications = context.getSystemService(NotificationManager::class.java)
    private var socket: ParcelFileDescriptor? = null
    private var reader: ImageReader? = null
    private var mirror: VirtualDisplay? = null
    private var size = Point()
    private val slots = HashMap<Long, Int>() // HardwareBuffer id -> slot, for the current reader
    private val held = HashMap<Int, Image>() // slot -> the image pc-screencast still reads
    private var nextSlot = 0 // slots are never reused within a cast
    private var sequence = 0L
    private var isWaiting = false // a frame waits for a slot to come back
    private var isEnded = false

    private val displayListener = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(displayId: Int) {}

        override fun onDisplayRemoved(displayId: Int) {}

        override fun onDisplayChanged(displayId: Int) {
            if (displayId == Portal.CAST_DISPLAY) resize()
        }
    }

    /** Any thread: the mirror and its socket, or null when they could not be made. */
    fun start(): Started? {
        val task = FutureTask(Callable { open() })
        handler.post(task)
        val started = runCatching { task.get(START_TIMEOUT_MS, TimeUnit.MILLISECONDS) }.getOrNull()
        if (started == null) stop()
        return started
    }

    /** Any thread, any number of times: the mirror, the socket (so pc-screencast ends) and the notification go. */
    fun stop() {
        handler.post(::end)
    }

    private fun open(): Started? {
        val pair = runCatching { ParcelFileDescriptor.createSocketPair(OsConstants.SOCK_SEQPACKET) }.getOrNull() ?: return null
        socket = pair[0]
        val first = readSize()
        val isMirrored = first != null && runCatching { createMirror(first) }
            .onFailure { Log.w(TAG, "screen cast: ${it.message}") }.isSuccess
        if (first == null || !isMirrored) {
            closeQuietly(pair[1])
            return null
        }
        size = first
        displays.registerDisplayListener(displayListener, handler)
        val releases = pair[0].dup()
        Thread({ readReleases(releases) }, "screencast-$serial-releases").start()
        showNotification()
        return Started(pair[1], first.x, first.y)
    }

    private fun readSize(): Point? {
        val display = displays.getDisplay(Portal.CAST_DISPLAY) ?: return null
        val point = Point()
        @Suppress("DEPRECATION")
        display.getRealSize(point)
        return point.takeIf { it.x > 0 && it.y > 0 }
    }

    private fun readDensityDpi() = context.resources.displayMetrics.densityDpi

    private fun createReader(next: Point): ImageReader =
        ImageReader.newInstance(next.x, next.y, PixelFormat.RGBX_8888, MAX_IMAGES, BUFFER_USAGE).apply {
            setOnImageAvailableListener({ onImageAvailable(it) }, handler)
        }

    private fun createMirror(first: Point) {
        val created = createReader(first)
        mirror = displays.createVirtualDisplay(
            DISPLAY_PREFIX + serial, first.x, first.y, readDensityDpi(), created.surface, DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR,
        ) ?: run {
            created.close()
            error("no virtual display")
        }
        reader = created
    }

    // A rotation or a new resolution: a reader of the new size, and pc-screencast forgets the old buffers.
    private fun resize() {
        val next = readSize() ?: return
        val fd = socket?.fd ?: return
        if (isEnded || next == size) return
        size = next
        val old = reader
        val created = createReader(next)
        mirror?.resize(next.x, next.y, readDensityDpi())
        mirror?.surface = created.surface
        reader = created
        slots.clear()
        held.clear()
        isWaiting = false
        if (!ScreenCastNative.nativeSendClear(fd)) end()
        old?.close()
    }

    // acquireLatestImage holds two images for a moment: one more than the slots pc-screencast may hold.
    private fun onImageAvailable(source: ImageReader) {
        if (source !== reader || isEnded) return
        if (held.size > MAX_IMAGES - 2) {
            isWaiting = true
            return
        }
        val image = runCatching { source.acquireLatestImage() }.getOrNull() ?: return
        send(image)
    }

    private fun send(image: Image) {
        val fd = socket?.fd ?: return image.close()
        val buffer = image.hardwareBuffer ?: return image.close()
        val slot = try {
            slotOf(buffer, fd)
        } finally {
            buffer.close()
        }
        if (slot == null) return image.close()
        waitForGpu(image)
        if (!ScreenCastNative.nativeSendFrame(fd, slot, sequence++, image.timestamp)) {
            image.close()
            return end()
        }
        held.put(slot, image)?.close()
    }

    // A buffer of the reader's pool goes to pc-screencast the first time a frame is in it. One that cannot go (not
    // minigbm's, or the socket closed) would leave the cast without a picture: the cast ends.
    private fun slotOf(buffer: HardwareBuffer, fd: Int): Int? {
        slots[buffer.id]?.let { return it }
        if (slots.size >= MAX_SLOTS) return null
        val slot = nextSlot++
        if (!ScreenCastNative.nativeSendBuffer(fd, slot, buffer)) {
            Log.w(TAG, "screen cast: buffer $slot not sent, the cast ends")
            end()
            return null
        }
        slots[buffer.id] = slot
        return slot
    }

    private fun waitForGpu(image: Image) {
        val fence = runCatching { image.fence }.getOrNull() ?: return
        try {
            if (fence.isValid) fence.await(FENCE_TIMEOUT)
        } finally {
            fence.close()
        }
    }

    private fun release(slot: Int) {
        held.remove(slot)?.close()
        if (!isWaiting) return
        isWaiting = false
        reader?.let(::onImageAvailable)
    }

    // Its own fd: end() closes the cast's, after shutting the socket down so that this read returns.
    private fun readReleases(fd: ParcelFileDescriptor) {
        try {
            for (slot in generateSequence { ScreenCastNative.nativeReadRelease(fd.fd).takeIf { it >= 0 } }) {
                handler.post { release(slot) }
            }
        } finally {
            closeQuietly(fd)
            handler.post(::end)
        }
    }

    private fun end() {
        if (isEnded) return
        isEnded = true
        displays.unregisterDisplayListener(displayListener)
        mirror?.release()
        reader?.close()
        held.clear()
        socket?.let {
            runCatching { Os.shutdown(it.fileDescriptor, OsConstants.SHUT_RDWR) }
            closeQuietly(it)
        }
        notifications.cancel(NOTIFICATION_TAG, serial)
        thread.quitSafely()
        onEnded(this)
    }

    // Not a silent one: the silent section shows it collapsed, Stop hidden. At default importance it is the newest
    // of the alerting ones, so the shade opens it with Stop in view, as Android's screen recording; without sound.
    private fun showNotification() {
        notifications.deleteNotificationChannel(OLD_CHANNEL)
        notifications.createNotificationChannel(
            NotificationChannel(CHANNEL, context.getString(R.string.screencast_channel), NotificationManager.IMPORTANCE_DEFAULT).apply {
                setSound(null, null)
                enableVibration(false)
            },
        )
        val intent = Intent(ACTION_STOP, Uri.fromParts(URI_SCHEME, serial.toString(), null), context, ScreenCastStopReceiver::class.java)
        val stop = PendingIntent.getBroadcast(context, serial, intent, PendingIntent.FLAG_IMMUTABLE)
        val notification = Notification.Builder(context, CHANNEL)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle(context.getString(R.string.screencast_sharing, label))
            .setContentText(context.getString(R.string.screencast_sharing_text))
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setCategory(Notification.CATEGORY_STATUS)
            .addAction(Notification.Action.Builder(null, context.getString(R.string.screencast_stop), stop).build())
            .build()
        notifications.notify(NOTIFICATION_TAG, serial, notification)
    }

    private fun closeQuietly(fd: ParcelFileDescriptor) {
        runCatching { fd.close() }
    }

    companion object {
        private const val TAG = "PcWayland"
        private const val CHANNEL = "screencast_active"
        private const val OLD_CHANNEL = "screencast" // silent: a channel's importance cannot be raised by its app
        private const val NOTIFICATION_TAG = "screencast"
        private const val URI_SCHEME = "pcwayland-cast"
        const val ACTION_STOP = "org.lineageos.pcwayland.action.STOP_SCREENCAST"

        /** Our mirrors' display names: DisplaySync leaves them out of the compositor's outputs. */
        private const val DISPLAY_PREFIX = "pc-screencast-"

        // A few frames in flight; the gralloc gives linear buffers the container can map (the MemFd fallback).
        private const val MAX_IMAGES = 6
        private const val MAX_SLOTS = 16
        private val BUFFER_USAGE = HardwareBuffer.USAGE_GPU_COLOR_OUTPUT or HardwareBuffer.USAGE_CPU_READ_OFTEN
        private const val START_TIMEOUT_MS = 5_000L
        private val FENCE_TIMEOUT: Duration = Duration.ofMillis(100)
        private val SERIALS = AtomicInteger()

        fun isMirror(display: Display) = display.name.startsWith(DISPLAY_PREFIX)

        /** The cast a Stop intent names (ScreenCastStopReceiver). */
        fun serialOf(intent: Intent): Int? = intent.data?.schemeSpecificPart?.toIntOrNull()
    }
}

/** The JNI of the cast socket (native/android/screencast.cc); the descriptors are plain fd numbers. */
object ScreenCastNative {
    init {
        System.loadLibrary("pcwayland_jni")
    }

    @JvmStatic external fun nativeSendBuffer(socket: Int, slot: Int, buffer: HardwareBuffer): Boolean

    @JvmStatic external fun nativeSendFrame(socket: Int, slot: Int, sequence: Long, timeNs: Long): Boolean

    @JvmStatic external fun nativeSendClear(socket: Int): Boolean

    /** Blocks for the next slot pc-screencast gives back; -1 once the socket ends. */
    @JvmStatic external fun nativeReadRelease(socket: Int): Int
}
