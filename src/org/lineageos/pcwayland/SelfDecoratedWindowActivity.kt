package org.lineageos.pcwayland

/**
 * A Linux window that draws its own title bar (GTK4 and libadwaita header bars). Its manifest entry
 * declares org.lineageos.desktop.PROPERTY_SELF_DECORATED, so desktop windowing gives its task resize
 * edges and no caption; the client's title bar moves, resizes, maximizes and minimizes it.
 */
class SelfDecoratedWindowActivity : WindowActivity()
