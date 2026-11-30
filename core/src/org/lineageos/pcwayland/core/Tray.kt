package org.lineageos.pcwayland.core

/** A tray icon of a container's app (pc_tray_item_v1), as the compositor committed it. */
data class TrayItem(
    val id: Int,
    val title: String,
    val tooltip: String,
    val status: TrayStatus,
    val isMenu: Boolean,
    val icon: TrayIcon,
    val menu: List<TrayMenuEntry>,
)

enum class TrayStatus(val code: Int) {
    Passive(0), Active(1), NeedsAttention(2);

    companion object {
        fun of(code: Int): TrayStatus = entries.firstOrNull { it.code == code } ?: Active
    }
}

enum class TrayIconFormat(val code: Int) {
    None(0), Png(1), Svg(2), Argb32(3);

    companion object {
        fun of(code: Int): TrayIconFormat = entries.firstOrNull { it.code == code } ?: None
    }
}

/** The icon's bytes as the app sent them; [width] and [height] only for [TrayIconFormat.Argb32]. */
class TrayIcon(val format: TrayIconFormat, val width: Int, val height: Int, val bytes: ByteArray)

/** One entry of a tray icon's menu; [flags] are pc_tray_item_v1.menu_flags. */
data class TrayMenuEntry(
    val id: Int,
    val label: String,
    val flags: Int,
    val children: List<TrayMenuEntry>,
) {
    val isDisabled get() = flags and DISABLED != 0
    val isSeparator get() = flags and SEPARATOR != 0
    val isCheckbox get() = flags and CHECKBOX != 0
    val isRadio get() = flags and RADIO != 0
    val isChecked get() = flags and CHECKED != 0

    companion object {
        const val DISABLED = 1
        const val SEPARATOR = 2
        const val CHECKBOX = 4
        const val RADIO = 8
        const val CHECKED = 16

        /**
         * The menu from the compositor's parallel arrays (parents before children, 0 the top level) and the
         * labels, each ended by a 0 byte. An entry whose parent is not there is dropped.
         */
        fun treeOf(ids: IntArray, parents: IntArray, flags: IntArray, labels: ByteArray): List<TrayMenuEntry> {
            val texts = labels.decodeToString().split('\u0000')
            val count = minOf(ids.size, parents.size, flags.size, texts.size)
            val childrenOf = HashMap<Int, MutableList<Int>>()
            for (i in 0 until count) childrenOf.getOrPut(parents[i]) { mutableListOf() }.add(i)

            fun build(parent: Int, depth: Int): List<TrayMenuEntry> =
                if (depth > MAX_DEPTH) emptyList()
                else childrenOf[parent].orEmpty().map { i ->
                    TrayMenuEntry(ids[i], texts[i], flags[i], build(ids[i], depth + 1))
                }
            return build(0, 1)
        }

        // The compositor already caps the depth at 4; this only guards against a loop of ids.
        private const val MAX_DEPTH = 8
    }
}
