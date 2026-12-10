package org.lineageos.pcwayland.core

/** What an Android drag is offered as to the Linux apps (the types a Wayland data offer lists). */
object DragOffer {
    const val URI_LIST = "text/uri-list"
    private const val TEXT_PREFIX = "text/"
    private val TEXT = listOf("text/plain;charset=utf-8", "text/plain", "UTF8_STRING", "TEXT", "STRING")

    /**
     * The types a Linux app can ask for out of a drag that carries [androidTypes]: text when it carries any,
     * and a file list when it carries anything that is not text (a file of any type) or a text/uri-list.
     */
    fun waylandTypesOf(androidTypes: List<String>): List<String> {
        val hasText = androidTypes.any { it.startsWith(TEXT_PREFIX) && it != URI_LIST }
        val hasFiles = androidTypes.any { !it.startsWith(TEXT_PREFIX) || it == URI_LIST }
        return (if (hasText) TEXT else emptyList()) + (if (hasFiles) listOf(URI_LIST) else emptyList())
    }
}
