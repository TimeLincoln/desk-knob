package com.deskknob.companion

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class KnobSettingsTest {
    private val sent = mutableListOf<String>()
    private val s = KnobSettings { sent += it }

    @Test fun report() {
        listOf("CFG time24\t1\t1", "CFG place\t59.91 10.75 Oslo\t1", "CFG wifi\t1 3\tMy net 5", "CFG bt\t1 1 75\tPixel",
            "CFG bond\taa:bb 1\tPixel", "CFG bond\tcc:dd 0").forEach { assertTrue(s.onLine(it)) }
        assertNull(s.report) // only once complete
        s.onLine("CFG end")
        assertEquals(Report(Wifi(true, 3, "My net 5"), Bluetooth(true, true, 75), listOf(Paired("aa:bb", true, "Pixel"), Paired("cc:dd", false, ""))), s.report)
        listOf("CFG wifi\t0 0", "CFG bt\t1 1 0", "CFG end").forEach(s::onLine) // the ends of lines are trimmed
        assertEquals(Report(Wifi(false, 0, ""), Bluetooth(true, true, 0), emptyList()), s.report)
        assertFalse(s.onLine("CAMOPEN"))
    }

    @Test fun networks() {
        s.look()
        listOf("NET 3 1\tHome", "NET 1 0\tCafe: free", "NET end").forEach { assertTrue(s.onLine(it)) }
        assertEquals(listOf(Network("Home", 3, true), Network("Cafe: free", 1, false)), s.networks)
        assertFalse(s.looking)
    }

    @Test fun easy() {
        s.shareEasily()
        assertTrue(s.easyWaiting)
        assertTrue(s.onLine("NET easy\tDPP:C:81/6;M:aabbccddeeff;K:abc=;;"))
        assertEquals("DPP:C:81/6;M:aabbccddeeff;K:abc=;;", s.easyCode); assertFalse(s.easyWaiting)
        s.sharedEasily(true)
        s.onLine("NET easy\tgot"); assertNull(s.easyCode)
        s.sharedEasily(false)
        assertEquals(listOf("SET easy\t1", "SET easy\t0"), sent)
    }

    @Test fun commands() {
        assertTrue(s.join("Home", "a b"))
        assertFalse(s.join("", "x")); assertFalse(s.join("a\tb", "x")); assertFalse(s.join("é".repeat(17), ""))
        s.setWifi(false); s.forgetDevice(Paired("aa:bb", false, "")); s.forgetNetwork()
        assertEquals(listOf("WIFI Home\ta b", "SET wifi\t0", "SET unbond\taa:bb", "WIFI"), sent)
    }
}
