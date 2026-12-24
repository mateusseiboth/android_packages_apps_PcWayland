package org.lineageos.pcwayland

import android.app.Activity
import android.app.AlertDialog
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.os.CancellationSignal
import android.os.ParcelFileDescriptor
import android.print.PageRange
import android.print.PrintAttributes
import android.print.PrintDocumentAdapter
import android.print.PrintDocumentInfo
import android.print.PrintManager
import android.provider.DocumentsContract
import android.view.WindowManager
import android.webkit.MimeTypeMap
import org.lineageos.pcwayland.core.PortalRequest
import java.io.File
import java.io.FileOutputStream
import kotlin.reflect.KClass

/**
 * What a Linux app asked through the portal and the person answers in Android ([LinuxPortal]): the document
 * picker (open files or a folder, save a file), a permission question, sharing the screen, global shortcuts, typing
 * into Linux windows, or Android's print dialog for a PDF. No window of its own; it ends once answered.
 */
class PortalActivity : Activity() {
    private val portal get() = (application as WaylandApp).portal
    private val token get() = intent.getStringExtra(EXTRA_TOKEN).orEmpty()
    private var isAnswered = false
    private var question: AlertDialog? = null // an overlay: it goes with this activity by hand

    private val starters: Map<KClass<out PortalRequest>, (LinuxPortal.Waiting) -> Unit> = mapOf(
        PortalRequest.OpenFiles::class to { pick(openIntentOf(it.request as PortalRequest.OpenFiles)) },
        PortalRequest.SaveFile::class to { pick(saveIntentOf(it.request as PortalRequest.SaveFile)) },
        PortalRequest.Access::class to { ask(it.request as PortalRequest.Access) },
        PortalRequest.ScreenCastStart::class to ::askToShare,
        PortalRequest.ShortcutsBind::class to ::askForShortcuts,
        PortalRequest.RemoteStart::class to ::askToType,
        PortalRequest.Print::class to { print(it.request as PortalRequest.Print, it.printFile) },
    )

    // By isDirectory.
    private val openIntents: Map<Boolean, (PortalRequest.OpenFiles) -> Intent> = mapOf(
        true to { _ -> Intent(Intent.ACTION_OPEN_DOCUMENT_TREE) },
        false to { request ->
            Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                .setType(request.mimeTypes.singleOrNull() ?: ANY_TYPE)
                .putExtra(Intent.EXTRA_MIME_TYPES, request.mimeTypes.toTypedArray())
                .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, request.isMultiple)
        },
    )

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (savedInstanceState != null) return
        val waiting = portal.waitingOf(token)
        val starter = waiting?.let { starters[it.request::class] }
        if (waiting == null || starter == null) return finish()
        starter(waiting)
    }

    override fun onDestroy() {
        question?.dismiss()
        answer(false)
        super.onDestroy()
    }

    @Deprecated("Activity results")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        isAnswered = true
        portal.onDocuments(token, urisOf(data).takeIf { resultCode == RESULT_OK }.orEmpty())
        finish()
    }

    private fun answer(isDone: Boolean) {
        if (isAnswered) return
        isAnswered = true
        portal.onAnswered(token, isDone)
    }

    private fun pick(intent: Intent) {
        try {
            @Suppress("DEPRECATION")
            startActivityForResult(intent, REQUEST_DOCUMENTS)
        } catch (e: ActivityNotFoundException) {
            finish()
        }
    }

    private fun openIntentOf(request: PortalRequest.OpenFiles) = openIntents.getValue(request.isDirectory)(request)

    private fun saveIntentOf(request: PortalRequest.SaveFile): Intent {
        val extension = request.name.substringAfterLast('.', "").lowercase()
        val type = request.mimeType.ifEmpty { MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension) ?: BINARY_TYPE }
        return Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(type)
            .putExtra(Intent.EXTRA_TITLE, request.name)
            .apply { request.folder.takeIf { it.isNotEmpty() }?.let { putExtra(DocumentsContract.EXTRA_INITIAL_URI, folderUriOf(it)) } }
    }

    // A folder of the storage as Android's storage provider names it ("primary:<path>").
    private fun folderUriOf(folder: String): Uri = DocumentsContract.buildDocumentUri(STORAGE_AUTHORITY, "$STORAGE_ROOT:$folder")

    private fun urisOf(data: Intent?): List<Uri> {
        val clip = data?.clipData ?: return listOfNotNull(data?.data)
        return (0 until clip.itemCount).mapNotNull { clip.getItemAt(it).uri }
    }

    private fun ask(request: PortalRequest.Access) {
        AlertDialog.Builder(this)
            .setTitle(request.title)
            .setMessage(listOf(request.subtitle, request.body).filter { it.isNotBlank() }.joinToString("\n\n"))
            .setPositiveButton(request.grantLabel.ifEmpty { getString(R.string.portal_access_grant) }) { _, _ -> answer(true) }
            .setNegativeButton(request.denyLabel.ifEmpty { getString(R.string.portal_access_deny) }) { _, _ -> answer(false) }
            .setOnDismissListener { finish() }
            .showOnTop()
    }

    private fun askToShare(waiting: LinuxPortal.Waiting) {
        val request = waiting.request as PortalRequest.ScreenCastStart
        AlertDialog.Builder(this)
            .setTitle(getString(R.string.screencast_title, request.appId.ifEmpty { waiting.peer.container }))
            .setMessage(R.string.screencast_message)
            .setPositiveButton(R.string.screencast_share) { _, _ -> answer(true) }
            .setNegativeButton(R.string.portal_access_deny) { _, _ -> answer(false) }
            .setOnDismissListener { finish() }
            .showOnTop()
    }

    // The keys and what each does; then the ones the app cannot have (their keys are in use or unknown here).
    private fun askForShortcuts(waiting: LinuxPortal.Waiting) {
        val request = waiting.request as PortalRequest.ShortcutsBind
        val plan = waiting.shortcutPlan ?: return finish()
        val lines = plan.asked.map { "${it.keys?.label.orEmpty()}: ${it.description.ifEmpty { it.shortcutId }}" }
        val refused = plan.refused.map { it.description.ifEmpty { it.id } }
        val message = listOfNotNull(
            lines.joinToString("\n"),
            refused.takeIf { it.isNotEmpty() }?.let { getString(R.string.shortcuts_refused, it.joinToString(", ")) },
        ).joinToString("\n\n")
        AlertDialog.Builder(this)
            .setTitle(titleOf(request.appId, waiting.peer.container, R.string.shortcuts_title, R.string.shortcuts_title_unknown))
            .setMessage(message)
            .setPositiveButton(R.string.portal_access_grant) { _, _ -> answer(true) }
            .setNegativeButton(R.string.portal_access_deny) { _, _ -> answer(false) }
            .setOnDismissListener { finish() }
            .showOnTop()
    }

    private fun askToType(waiting: LinuxPortal.Waiting) {
        val request = waiting.request as PortalRequest.RemoteStart
        AlertDialog.Builder(this)
            .setTitle(titleOf(request.appId, waiting.peer.container, R.string.remote_title, R.string.remote_title_unknown))
            .setMessage(R.string.remote_message)
            .setPositiveButton(R.string.portal_access_grant) { _, _ -> answer(true) }
            .setNegativeButton(R.string.portal_access_deny) { _, _ -> answer(false) }
            .setOnDismissListener { finish() }
            .showOnTop()
    }

    // Outside Flatpak the app id is usually empty: the container names where the app runs.
    private fun titleOf(appId: String, container: String, withApp: Int, withContainer: Int): String =
        appId.takeIf { it.isNotEmpty() }?.let { getString(withApp, it) } ?: getString(withContainer, container)

    // The question is an application overlay, over every window of the desktop. This activity is a transparent
    // task that the shell keeps fullscreen, out of the desk, and the desk comes back over it as soon as a Linux
    // window opens or is raised there: OBS opens its source's properties while it asks to share the screen, and the
    // question was hidden under them. An overlay stays over the desk and its new windows and takes the focus (a
    // window without an activity is not held back by the focused app).
    private fun AlertDialog.Builder.showOnTop() {
        question = create().apply {
            window?.setType(WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY)
            show()
        }
    }

    // The print dialog belongs to this activity: it ends when the print framework is done with the PDF.
    private fun print(request: PortalRequest.Print, file: File?) {
        file ?: return finish()
        val name = request.title.ifEmpty { getString(R.string.portal_print_job) }
        getSystemService(PrintManager::class.java).print(name, PdfAdapter(name, file), PrintAttributes.Builder().build())
    }

    private inner class PdfAdapter(private val name: String, private val file: File) : PrintDocumentAdapter() {
        @Volatile
        private var isWritten = false

        override fun onLayout(
            oldAttributes: PrintAttributes?,
            newAttributes: PrintAttributes,
            cancellationSignal: CancellationSignal,
            callback: LayoutResultCallback,
            extras: Bundle?,
        ) {
            if (cancellationSignal.isCanceled) return callback.onLayoutCancelled()
            val info = PrintDocumentInfo.Builder(name).setContentType(PrintDocumentInfo.CONTENT_TYPE_DOCUMENT).build()
            callback.onLayoutFinished(info, oldAttributes != newAttributes)
        }

        // Off the main thread: a PDF can be large.
        override fun onWrite(
            pages: Array<out PageRange>,
            destination: ParcelFileDescriptor,
            cancellationSignal: CancellationSignal,
            callback: WriteResultCallback,
        ) {
            Thread {
                runCatching { file.inputStream().use { input -> FileOutputStream(destination.fileDescriptor).use { input.copyTo(it) } } }
                    .onSuccess {
                        isWritten = true
                        callback.onWriteFinished(arrayOf(PageRange.ALL_PAGES))
                    }
                    .onFailure { callback.onWriteFailed(it.message) }
            }.start()
        }

        override fun onFinish() {
            answer(isWritten)
            finish()
        }
    }

    companion object {
        private const val EXTRA_TOKEN = "org.lineageos.pcwayland.extra.PORTAL_TOKEN"
        private const val REQUEST_DOCUMENTS = 1
        private const val ANY_TYPE = "*/*"
        private const val BINARY_TYPE = "application/octet-stream"
        private const val STORAGE_AUTHORITY = "com.android.externalstorage.documents"

        /** ExternalStorageProvider's id of the person's own storage (/storage/emulated/<user>). */
        private const val STORAGE_ROOT = "primary"

        fun intentOf(context: Context, token: String): Intent =
            Intent(context, PortalActivity::class.java).putExtra(EXTRA_TOKEN, token)
    }
}
