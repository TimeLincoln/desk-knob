package com.deskknob.companion

import android.content.Context
import android.graphics.Bitmap
import android.graphics.ImageDecoder
import android.graphics.BitmapFactory
import android.net.ConnectivityManager
import android.net.Network as AndroidNetwork
import android.net.NetworkCapabilities
import android.net.NetworkRequest
import android.net.Uri
import android.net.wifi.WifiInfo
import android.net.wifi.WifiManager
import android.os.Build
import com.google.zxing.BarcodeFormat
import com.google.zxing.BinaryBitmap
import com.google.zxing.DecodeHintType
import com.google.zxing.RGBLuminanceSource
import com.google.zxing.common.HybridBinarizer
import com.google.zxing.multi.qrcode.QRCodeMultiReader
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.withTimeoutOrNull

/** A network as the QR codes for Wi-Fi hold it. */
data class WifiCode(val name: String, val password: String)

/** Reads WIFI:T:WPA;S:name;P:password;; where a backslash goes before a special character. Null if it is something else. */
fun parseWifiCode(text: String): WifiCode? {
    if (!text.startsWith("WIFI:", ignoreCase = true)) return null
    val fields = HashMap<String, String>()
    val part = StringBuilder()
    var key: String? = null
    var i = 5
    while (i < text.length) {
        val c = text[i++]
        when {
            c == '\\' && i < text.length -> part.append(text[i++])
            c == ':' && key == null -> { key = part.toString().uppercase(); part.clear() }
            c == ';' -> { key?.let { fields[it] = part.toString() }; key = null; part.clear() }
            else -> part.append(c)
        }
    }
    val name = fields["S"].orEmpty()
    if (name.isEmpty() || !fields["E"].isNullOrEmpty()) return null // E: a company network that wants a user name too
    return WifiCode(name, if (fields["T"].equals("nopass", ignoreCase = true)) "" else fields["P"].orEmpty())
}

object PhoneWifi {
    /** Whether the phone can send a network to the knob itself (Wi-Fi Easy Connect). */
    fun canShareEasily(context: Context) =
        Build.VERSION.SDK_INT >= 29 && (context.applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager).isEasyConnectSupported

    /** The name of the network the phone is on, or null: none, no permission, or the phone's location is off. */
    suspend fun current(context: Context): String? {
        val info = if (Build.VERSION.SDK_INT >= 31) fromCallback(context) else
            @Suppress("DEPRECATION") (context.applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager).connectionInfo
        val name = info?.ssid ?: return null
        // quoted when it is text; otherwise "<unknown ssid>" or hex digits
        return if (name.length > 2 && name.startsWith("\"") && name.endsWith("\"")) name.substring(1, name.length - 1) else null
    }

    @androidx.annotation.RequiresApi(31)
    private suspend fun fromCallback(context: Context): WifiInfo? {
        val answer = CompletableDeferred<WifiInfo?>()
        val callback = object : ConnectivityManager.NetworkCallback(FLAG_INCLUDE_LOCATION_INFO) {
            override fun onCapabilitiesChanged(network: AndroidNetwork, caps: NetworkCapabilities) {
                (caps.transportInfo as? WifiInfo)?.let { answer.complete(it) }
            }
        }
        val manager = context.getSystemService(ConnectivityManager::class.java)
        manager.registerNetworkCallback(NetworkRequest.Builder().addTransportType(NetworkCapabilities.TRANSPORT_WIFI).build(), callback)
        try { return withTimeoutOrNull(3000) { answer.await() } } finally { manager.unregisterNetworkCallback(callback) }
    }

    /** The network in a picture of a Wi-Fi QR code, or null. */
    fun fromPicture(context: Context, uri: Uri): WifiCode? = try {
        val picture = load(context, uri)
        val pixels = IntArray(picture.width * picture.height)
        picture.getPixels(pixels, 0, picture.width, 0, 0, picture.width, picture.height)
        val light = RGBLuminanceSource(picture.width, picture.height, pixels)
        val hints = mapOf(DecodeHintType.TRY_HARDER to true, DecodeHintType.POSSIBLE_FORMATS to listOf(BarcodeFormat.QR_CODE))
        // a phone in dark mode may show the code light on dark
        listOf(light, light.invert()).firstNotNullOfOrNull { source ->
            runCatching { QRCodeMultiReader().decodeMultiple(BinaryBitmap(HybridBinarizer(source)), hints) }.getOrNull()
                ?.firstNotNullOfOrNull { parseWifiCode(it.text) }
        }
    } catch (e: Exception) { null }

    private fun load(context: Context, uri: Uri): Bitmap {
        val most = 1600
        if (Build.VERSION.SDK_INT >= 28) return ImageDecoder.decodeBitmap(ImageDecoder.createSource(context.contentResolver, uri)) { d, info, _ ->
            d.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
            val big = maxOf(info.size.width, info.size.height)
            if (big > most) d.setTargetSize(maxOf(1, info.size.width * most / big), maxOf(1, info.size.height * most / big))
        }
        val size = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        context.contentResolver.openInputStream(uri).use { BitmapFactory.decodeStream(it, null, size) }
        val small = BitmapFactory.Options().apply { inSampleSize = maxOf(1, maxOf(size.outWidth, size.outHeight) / most) }
        return context.contentResolver.openInputStream(uri).use { BitmapFactory.decodeStream(it, null, small)!! }
    }
}
