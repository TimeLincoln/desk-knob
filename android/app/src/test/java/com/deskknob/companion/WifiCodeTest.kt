package com.deskknob.companion

import com.google.zxing.BarcodeFormat
import com.google.zxing.BinaryBitmap
import com.google.zxing.RGBLuminanceSource
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.multi.qrcode.QRCodeMultiReader
import com.google.zxing.qrcode.QRCodeWriter
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class WifiCodeTest {
    @Test fun plain() = assertEquals(WifiCode("Home", "secret123"), parseWifiCode("WIFI:T:WPA;S:Home;P:secret123;H:false;;"))
    @Test fun anyOrder() = assertEquals(WifiCode("Home", "p"), parseWifiCode("WIFI:S:Home;T:SAE;P:p;;"))
    @Test fun special() = assertEquals(WifiCode("a;b:c", "p\\q\"r,;"), parseWifiCode("WIFI:S:a\\;b\\:c;T:WPA;P:p\\\\q\\\"r\\,\\;;;"))
    @Test fun colonInPassword() = assertEquals(WifiCode("Home", "a:b"), parseWifiCode("WIFI:S:Home;P:a:b;;"))
    @Test fun open() = assertEquals(WifiCode("Cafe", ""), parseWifiCode("WIFI:S:Cafe;T:nopass;P:;;"))
    @Test fun other() {
        assertNull(parseWifiCode("https://example.com"))
        assertNull(parseWifiCode("WIFI:T:WPA;P:x;;"))
        assertNull(parseWifiCode("WIFI:S:Work;T:WPA2-EAP;E:PEAP;P:x;;"))
    }
    @Test fun fromACode() { // drawn into a larger picture, dark on light and light on dark
        val text = "WIFI:T:WPA;S:Home;P:secret123;;"
        val code = QRCodeWriter().encode(text, BarcodeFormat.QR_CODE, 400, 400)
        val w = 720; val h = 1600
        val pixels = IntArray(w * h) { i -> val x = i % w - 160; val y = i / w - 500; if (x in 0..399 && y in 0..399 && code[x, y]) 0xFF000000.toInt() else 0xFFFFFFFF.toInt() }
        for (dark in listOf(false, true)) {
            val shown = if (dark) IntArray(pixels.size) { pixels[it] xor 0xFFFFFF } else pixels
            val light = RGBLuminanceSource(w, h, shown)
            val found = QRCodeMultiReader().decodeMultiple(BinaryBitmap(HybridBinarizer(if (dark) light.invert() else light)))
            assertEquals(WifiCode("Home", "secret123"), parseWifiCode(found[0].text))
        }
    }
}
