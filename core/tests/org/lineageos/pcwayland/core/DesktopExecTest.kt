package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Test

class DesktopExecTest {
    @Test
    fun fieldCodesAreRemoved() {
        assertEquals(listOf("gedit"), DesktopExec.argvOf("gedit %U"))
        assertEquals(listOf("app", "--new"), DesktopExec.argvOf("app %f --new %i %c %k"))
    }

    @Test
    fun quotedArgumentsKeepSpacesAndEscapes() {
        assertEquals(listOf("/opt/My App/run", "say \"hi\"", "a\$b"), DesktopExec.argvOf("\"/opt/My App/run\" \"say \\\"hi\\\"\" \"a\\\$b\""))
    }

    @Test
    fun doublePercentIsAPercent() {
        assertEquals(listOf("printf", "100%"), DesktopExec.argvOf("printf 100%%"))
    }

    @Test
    fun fieldCodesInsideAWordAreDropped() {
        assertEquals(listOf("app", "--file="), DesktopExec.argvOf("app --file=%f"))
    }

    @Test
    fun emptyOrUnterminatedLinesGiveNothing() {
        assertEquals(emptyList<String>(), DesktopExec.argvOf("   "))
        assertEquals(emptyList<String>(), DesktopExec.argvOf("app \"open"))
    }
}
