package org.lineageos.pcwayland.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class JsonTest {
    @Test
    fun readsObjectsArraysAndScalars() {
        val value = Json.parse("""{"a":1,"b":[true,false,null],"c":"x\"yé\n","d":-2.5}""") as Map<*, *>
        assertEquals(1L, value["a"])
        assertEquals(listOf(true, false, null), value["b"])
        assertEquals("x\"yé\n", value["c"])
        assertEquals(-2.5, value["d"])
    }

    @Test
    fun writesWhatItReads() {
        val text = Json.write(mapOf("id" to 3, "argv" to listOf("a b", "c\"d"), "env" to mapOf("K" to "v"), "pty" to false))
        assertEquals("""{"id":3,"argv":["a b","c\"d"],"env":{"K":"v"},"pty":false}""", text)
        assertEquals(mapOf("id" to 3L, "argv" to listOf("a b", "c\"d"), "env" to mapOf("K" to "v"), "pty" to false), Json.parse(text))
    }

    @Test
    fun brokenTextIsNull() {
        assertNull(Json.parseOrNull("{\"a\":"))
        assertNull(Json.parseOrNull("[1,]x"))
    }

    @Test
    fun controlCharactersAreEscaped() {
        assertEquals("\"\\u0001\\t\"", Json.write("\u0001\t"))
    }
}
