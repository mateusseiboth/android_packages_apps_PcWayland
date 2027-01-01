package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Replies with scripted lines and records what was sent. */
class ScriptedTransport(vararg replies: String) : DaemonTransport<String> {
    val sent = mutableListOf<String>()
    private val replies = ArrayDeque(replies.toList())
    var fdForNext: String? = null
    private var lastFd: String? = null

    override fun send(line: String, fd: String?) {
        sent.add(line)
    }

    override fun readLine(): String? {
        lastFd = fdForNext
        fdForNext = null
        return replies.removeFirstOrNull()
    }

    override fun takeFd(): String? = lastFd.also { lastFd = null }
}

class DaemonClientTest {
    @Test
    fun appsCarryArgvAndIcons() {
        val transport = ScriptedTransport(
            """{"id":1,"ok":true,"apps":[{"id":"org.gnome.TextEditor","name":"Editor de texto","exec":"gnome-text-editor %U",""" +
                """"argv":["gnome-text-editor"],"icon":"org.gnome.TextEditor","icon_path":"/usr/share/x.png","icon_format":"png",""" +
                """"terminal":false,"categories":["GNOME"]}]}""",
        )
        val result = DaemonClient(transport).apps("debian", "pt_BR") as DaemonResult.Ok
        val app = result.value.single()
        val expected = LinuxApp(
            "debian", "org.gnome.TextEditor", "Editor de texto", listOf("gnome-text-editor"), "png", false,
            icon = "org.gnome.TextEditor", categories = listOf("GNOME"),
        )
        assertEquals(expected, app)
        val request = mapOf("id" to 1L, "cmd" to "apps", "name" to "debian", "version" to 2L, "all" to true, "locale" to "pt_BR")
        assertEquals(request, Json.parse(transport.sent.single().trim()))
    }

    @Test
    fun anAppWithoutArgvFallsBackToItsExecLine() {
        val transport = ScriptedTransport("""{"id":1,"ok":true,"apps":[{"id":"x","name":"X","exec":"x --go %f","icon_format":null}]}""")
        val app = (DaemonClient(transport).apps("debian", null) as DaemonResult.Ok).value.single()
        assertEquals(listOf("x", "--go"), app.argv)
        assertEquals(null, app.iconFormat)
    }

    @Test
    fun containersAreListed() {
        val transport = ScriptedTransport("""{"id":1,"ok":true,"containers":[{"name":"debian","state":"running"},{"name":"arch","state":"stopped"}]}""")
        val result = DaemonClient(transport).containers() as DaemonResult.Ok
        assertEquals(listOf(LinuxContainer("debian", isRunning = true), LinuxContainer("arch", isRunning = false)), result.value)
    }

    @Test
    fun aContainerCarriesItsMicrophoneChoice() {
        val transport = ScriptedTransport("""{"id":1,"ok":true,"containers":[{"name":"debian","state":"running","microphone":"ask"}]}""")
        val result = DaemonClient(transport).containers() as DaemonResult.Ok
        assertEquals("ask", result.value.single().microphone)
    }

    @Test
    fun theMicrophoneChoiceIsSavedWithContainerOptions() {
        val transport = ScriptedTransport("""{"id":1,"ok":true,"container":{"name":"debian","microphone":"deny"}}""")
        assertEquals(DaemonResult.Ok(Unit), DaemonClient(transport).saveMicrophone("debian", "deny"))
        val request = Json.parse(transport.sent.single().trim()) as Map<*, *>
        assertEquals("container_options", request["cmd"])
        assertEquals("debian", request["name"])
        assertEquals("deny", request["microphone"])
    }

    @Test
    fun execSendsTheEnvironment() {
        val transport = ScriptedTransport("""{"id":1,"ok":true,"pid":42}""")
        val result = DaemonClient(transport).exec("debian", listOf("gedit"), mapOf("GDK_BACKEND" to "wayland"))
        assertEquals(DaemonResult.Ok(42L), result)
        val request = Json.parse(transport.sent.single().trim()) as Map<*, *>
        assertEquals("exec", request["cmd"])
        assertEquals(listOf("gedit"), request["argv"])
        assertEquals(mapOf("GDK_BACKEND" to "wayland"), request["env"])
        assertEquals(false, request["pty"])
    }

    @Test
    fun iconsComeWithTheirFd() {
        val transport = ScriptedTransport("""{"id":1,"ok":true,"fd":true,"format":"png","size":10}""")
        transport.fdForNext = "fd7"
        val result = DaemonClient(transport).icon("debian", "org.gnome.TextEditor") as DaemonResult.Ok
        assertEquals(IconFile("fd7", "png"), result.value)
    }

    @Test
    fun errorsKeepTheirCodeAndMessage() {
        val transport = ScriptedTransport("""{"id":1,"ok":false,"error":"exec_failed","message":"No such file"}""")
        assertEquals(
            DaemonResult.Failed("exec_failed", "No such file"),
            DaemonClient(transport).exec("debian", listOf("nope"), emptyMap()),
        )
    }

    @Test
    fun anErrorWithoutMessageHasAnEmptyOne() {
        val transport = ScriptedTransport("""{"id":1,"ok":false,"error":"not_found"}""")
        assertEquals(DaemonResult.Failed("not_found", ""), DaemonClient(transport).containers())
    }

    @Test
    fun aClosedConnectionIsUnreachable() {
        assertEquals(DaemonResult.Failed(DaemonClient.UNREACHABLE), DaemonClient(ScriptedTransport()).containers())
    }

    @Test
    fun eventsBeforeTheReplyAreSkipped() {
        val transport = ScriptedTransport("""{"id":1,"event":"progress"}""", """{"id":1,"ok":true,"containers":[]}""")
        assertTrue(DaemonClient(transport).containers() is DaemonResult.Ok)
    }
}
