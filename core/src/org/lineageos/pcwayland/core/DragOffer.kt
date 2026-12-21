package org.lineageos.pcwayland.core

/** What an Android drag is offered as to the Linux apps (the types a Wayland data offer lists). */
object DragOffer {
    const val URI_LIST = "text/uri-list"
    private const val TEXT_PREFIX = "text/"
    private val TEXT = listOf("text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "TEXT", "STRING")

    /**
     * The types a Linux app can ask for out of a drag that carries [androidTypes]: text when it carries any,
     * and a file list when it carries anything that is not text (a file of any type) or a text/uri-list.
     * [hasUris] is a drag that lends its URIs (View.DRAG_FLAG_GLOBAL_URI_READ, a file manager's drag): its
     * items are files even when their type is text (a .txt is "text/plain"), so the file list comes first.
     */
    fun waylandTypesOf(androidTypes: List<String>, hasUris: Boolean = false): List<String> {
        val hasText = androidTypes.any { it.startsWith(TEXT_PREFIX) && it != URI_LIST }
        val hasFiles = hasUris || androidTypes.any { !it.startsWith(TEXT_PREFIX) || it == URI_LIST }
        val text = if (hasText) TEXT else emptyList()
        val files = if (hasFiles) listOf(URI_LIST) else emptyList()
        return if (hasUris) files + text else text + files
    }

    /**
     * The text a Linux app reads from a drop: the [itemTexts] of its text items, else the container [paths] of
     * its files, one per line (as a file list pasted as text). Null when there is neither.
     */
    fun textOf(itemTexts: List<String>, paths: List<String>): String? =
        (itemTexts.takeIf { it.isNotEmpty() } ?: paths.takeIf { it.isNotEmpty() })?.joinToString("\n")
}
