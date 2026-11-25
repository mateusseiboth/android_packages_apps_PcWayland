package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Test

class ShortcutPlanTest {
    private fun app(container: String, id: String, name: String) = LinuxApp(container, id, name, listOf(id), "png", false)

    @Test
    fun newAppsAreAddedAndGoneOnesRemoved() {
        val plan = ShortcutPlan.of(listOf(app("debian", "gedit", "Text Editor")), setOf("debian/old"))
        assertEquals(listOf("debian/gedit"), plan.publish.map { it.id })
        assertEquals(setOf("debian/old"), plan.remove)
    }

    @Test
    fun terminalAppsAreLeftOut() {
        val vim = LinuxApp("debian", "vim", "Vim", listOf("vim"), null, true)
        assertEquals(emptyList<AppShortcut>(), ShortcutPlan.of(listOf(vim), emptySet()).publish)
    }

    @Test
    fun theSameNameInTwoContainersShowsTheContainer() {
        val plan = ShortcutPlan.of(listOf(app("debian", "gedit", "Text Editor"), app("arch", "gedit", "Text Editor")), emptySet())
        assertEquals(setOf("Text Editor (debian)", "Text Editor (arch)"), plan.publish.map { it.label }.toSet())
    }

    @Test
    fun aUniqueNameStaysPlain() {
        val plan = ShortcutPlan.of(listOf(app("debian", "gedit", "Text Editor")), emptySet())
        assertEquals("Text Editor", plan.publish.single().label)
    }

    @Test
    fun shortcutsAreSortedByLabel() {
        val plan = ShortcutPlan.of(listOf(app("d", "b", "Zeta"), app("d", "a", "alpha")), emptySet())
        assertEquals(listOf("alpha", "Zeta"), plan.publish.map { it.label })
    }

    @Test
    fun idsRoundTrip() {
        assertEquals("debian" to "org.gnome.TextEditor", AppShortcut.split("debian/org.gnome.TextEditor"))
        assertEquals(null, AppShortcut.split("broken"))
    }
}
