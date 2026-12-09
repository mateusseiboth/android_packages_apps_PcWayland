package org.lineageos.pcwayland.core

/**
 * The Android settings the containers follow (pc-containerd's `settings`, PROTOCOL.md): the language as glibc
 * names it ("pt_BR"), the time zone's Olson id, dark mode, the accent color ("#rrggbb", Monet's
 * system_accent1_500) and the pointer's size in px for X11 and GTK cursors.
 */
data class AndroidSettings(
    val locale: String?,
    val timeZone: String?,
    val isDark: Boolean,
    val accent: String?,
    val cursorSize: Int,
) {
    fun toFields(): Map<String, Any?> = listOfNotNull(
        locale?.let { "locale" to it },
        timeZone?.let { "time_zone" to it },
        "dark" to isDark,
        accent?.let { "accent" to it },
        "cursor_size" to cursorSize,
    ).toMap()

    companion object {
        /** Linux's default cursor size, for Android's pointer at scale 1. */
        const val BASE_CURSOR_SIZE = 24
        private const val MIN_CURSOR_SIZE = 8
        private const val MAX_CURSOR_SIZE = 256
        private val LANGUAGE = Regex("[a-z]{2,3}")
        private val TERRITORY = Regex("[A-Z]{2}|[0-9]{3}")

        /**
         * "pt-BR" -> "pt_BR", "zh-Hans-CN" -> "zh_CN", "en" -> "en"; null when the tag has no usable language.
         * Takes a BCP 47 tag (Locale.toLanguageTag), whose codes are the modern ones glibc uses ("he", "id").
         */
        fun localeOf(languageTag: String): String? {
            val parts = languageTag.split('-')
            val language = parts.first().lowercase().takeIf { LANGUAGE.matches(it) } ?: return null
            val territory = parts.drop(1).firstOrNull { TERRITORY.matches(it) }
            return territory?.let { "${language}_$it" } ?: language
        }

        /** "#rrggbb" of an ARGB color int. */
        fun hexOf(argb: Int) = "#%06x".format(argb and 0xffffff)

        /** wl_keyboard's repeat rate (keys per second, 0: no repeat) from Android's delay between repeats. */
        fun keyRepeatRateOf(isEnabled: Boolean, delayMs: Int): Int =
            (1000 / delayMs.coerceAtLeast(MIN_REPEAT_DELAY_MS)).takeIf { isEnabled } ?: 0

        private const val MIN_REPEAT_DELAY_MS = 10

        /** Android's pointer scale (Settings.System pointer_scale) as a cursor size. */
        fun cursorSizeOf(pointerScale: Float): Int =
            (BASE_CURSOR_SIZE * pointerScale).toInt().coerceIn(MIN_CURSOR_SIZE, MAX_CURSOR_SIZE)
    }
}
