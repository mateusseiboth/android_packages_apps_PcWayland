package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class AppWatchTest {
    private fun app(container: String, id: String) = LinuxApp(container, id, id, listOf(id), "png", false)
    private fun running(name: String) = LinuxContainer(name, isRunning = true)
    private fun stopped(name: String) = LinuxContainer(name, isRunning = false)

    @Test
    fun everyContainerIsReadAtFirst() {
        val watch = AppWatch()
        assertEquals(listOf("arch", "debian"), watch.containersToRead(listOf(stopped("arch"), running("debian")), "pt_BR"))
    }

    @Test
    fun theFirstListIsAChange() {
        val watch = AppWatch()
        val containers = listOf(running("debian"))
        watch.containersToRead(containers, "pt_BR")
        assertEquals(listOf(app("debian", "vlc")), watch.update(containers, mapOf("debian" to listOf(app("debian", "vlc")))))
    }

    @Test
    fun theSameListIsNoChange() {
        val watch = AppWatch()
        val containers = listOf(running("debian"))
        val apps = mapOf("debian" to listOf(app("debian", "vlc")))
        watch.update(containers, apps)
        assertNull(watch.update(containers, apps))
    }

    @Test
    fun anInstalledAppIsAChange() {
        val watch = AppWatch()
        val containers = listOf(running("debian"))
        watch.update(containers, mapOf("debian" to listOf(app("debian", "gedit"))))
        val after = watch.update(containers, mapOf("debian" to listOf(app("debian", "gedit"), app("debian", "vlc"))))
        assertEquals(listOf("gedit", "vlc"), after?.map { it.id })
    }

    @Test
    fun aRemovedAppIsAChange() {
        val watch = AppWatch()
        val containers = listOf(running("debian"))
        watch.update(containers, mapOf("debian" to listOf(app("debian", "gedit"), app("debian", "vlc"))))
        assertEquals(listOf("gedit"), watch.update(containers, mapOf("debian" to listOf(app("debian", "gedit"))))?.map { it.id })
    }

    @Test
    fun aStoppedContainerIsReadOnceThenRemembered() {
        val watch = AppWatch()
        val containers = listOf(stopped("arch"), running("debian"))
        watch.update(containers, mapOf("arch" to listOf(app("arch", "gimp")), "debian" to emptyList()))
        assertEquals(listOf("debian"), watch.containersToRead(containers, "pt_BR"))
        val after = watch.update(containers, mapOf("debian" to listOf(app("debian", "vlc"))))
        assertEquals(listOf("arch/gimp", "debian/vlc"), after?.map { AppShortcut.idOf(it) })
    }

    @Test
    fun aContainerThatJustStoppedIsReadOnceMore() {
        val watch = AppWatch()
        watch.update(listOf(running("debian")), mapOf("debian" to emptyList()))
        // Something may have been installed right before it stopped.
        assertEquals(listOf("debian"), watch.containersToRead(listOf(stopped("debian")), "pt_BR"))
    }

    @Test
    fun aDeletedContainerTakesItsAppsAway() {
        val watch = AppWatch()
        watch.update(listOf(stopped("arch"), running("debian")), mapOf("arch" to listOf(app("arch", "gimp")), "debian" to emptyList()))
        assertEquals(emptyList<LinuxApp>(), watch.update(listOf(running("debian")), mapOf("debian" to emptyList())))
    }

    @Test
    fun aContainerThatCouldNotBeReadKeepsItsApps() {
        val watch = AppWatch()
        val containers = listOf(running("debian"))
        watch.update(containers, mapOf("debian" to listOf(app("debian", "vlc"))))
        assertNull(watch.update(containers, emptyMap()))
        // And it is asked again next time.
        assertEquals(listOf("debian"), watch.containersToRead(containers, "pt_BR"))
    }

    @Test
    fun nothingIsPublishedWhileANewContainerCannotBeRead() {
        val watch = AppWatch()
        assertNull(watch.update(listOf(running("debian")), emptyMap()))
    }

    @Test
    fun anotherLocaleReadsEverythingAgain() {
        val watch = AppWatch()
        val containers = listOf(stopped("arch"))
        watch.containersToRead(containers, "pt_BR")
        watch.update(containers, mapOf("arch" to listOf(app("arch", "gimp"))))
        assertEquals(emptyList<String>(), watch.containersToRead(containers, "pt_BR"))
        assertEquals(listOf("arch"), watch.containersToRead(containers, "en_US"))
    }

    @Test
    fun runningContainersAreWatchedOftenOthersRarely() {
        val watch = AppWatch(runningPollMs = 5_000, idlePollMs = 30_000)
        assertEquals(5_000L, watch.nextDelayMs(listOf(stopped("arch"), running("debian"))))
        assertEquals(30_000L, watch.nextDelayMs(listOf(stopped("arch"))))
        assertEquals(30_000L, watch.nextDelayMs(emptyList()))
        // pc-containerd could not be reached.
        assertEquals(30_000L, watch.nextDelayMs(null))
    }
}
