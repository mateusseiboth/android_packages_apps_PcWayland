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
    fun terminalAppsAreListedAndNoDisplayOnesOnlyRun() {
        val vim = LinuxApp("debian", "vim", "Vim", listOf("vim"), null, true)
        val handler = LinuxApp("debian", "handler", "Handler", listOf("handler"), null, false, isHidden = true)
        val plan = ShortcutPlan.of(listOf(vim, handler), emptySet())
        assertEquals(listOf("debian/vim"), plan.publish.map { it.id })
        assertEquals(listOf("debian/handler", "debian/vim"), plan.entries.map { it.id })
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
    fun eachHostActivityTakesUpToTheLimit() {
        val apps = (1..5).map { app("d", "a$it", "App $it") }
        val plan = ShortcutPlan.of(apps, emptySet())
        assertEquals(listOf(listOf("d/a1", "d/a2"), listOf("d/a3", "d/a4"), listOf("d/a5")), plan.byHost(perHost = 2, hosts = 3).map { group -> group.map { it.id } })
    }

    @Test
    fun appsBeyondEveryHostAreLeftOut() {
        val apps = (1..5).map { app("d", "a$it", "App $it") }
        assertEquals(2, ShortcutPlan.of(apps, emptySet()).byHost(perHost = 2, hosts = 1).single().size)
    }

    @Test
    fun aPlanWithTheSameEntriesIsUnchanged() {
        val plan = ShortcutPlan.of(listOf(app("d", "a", "A")), emptySet())
        assertEquals(true, plan.isSameAs(mapOf("d/a" to "A")))
        assertEquals(false, plan.isSameAs(mapOf("d/a" to "B")))
        assertEquals(false, plan.isSameAs(emptyMap()))
    }

    @Test
    fun idsRoundTrip() {
        assertEquals("debian" to "org.gnome.TextEditor", AppShortcut.split("debian/org.gnome.TextEditor"))
        assertEquals(null, AppShortcut.split("broken"))
    }
}
