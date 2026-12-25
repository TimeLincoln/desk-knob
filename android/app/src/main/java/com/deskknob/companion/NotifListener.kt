package com.deskknob.companion

import android.app.Notification
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.util.Base64
import android.os.Handler
import android.os.Looper
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification

/** Sends each new phone notification to the knob as an `N` line, preceded by an `NI` icon line. Also gives the media relay its notification access. */
class NotifListener : NotificationListenerService() {
    private val h = Handler(Looper.getMainLooper())
    private var lastKey = ""
    private var lastAt = 0L

    override fun onListenerConnected() {
        KnobService.start(this)
    }

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        val n = sbn.notification ?: return
        if (sbn.packageName == packageName) return
        if (n.flags and (Notification.FLAG_ONGOING_EVENT or Notification.FLAG_GROUP_SUMMARY or Notification.FLAG_FOREGROUND_SERVICE) != 0) return
        val x = n.extras
        val title = x.getCharSequence(Notification.EXTRA_TITLE)?.toString() ?: ""
        val body = listOf(Notification.EXTRA_TEXT, Notification.EXTRA_BIG_TEXT).map { x.getCharSequence(it)?.toString() ?: "" }.maxByOrNull { it.length } ?: ""
        if (title.isBlank() && body.isBlank()) return
        val app = label(sbn)
        val key = "${sbn.packageName}|$title|$body"
        val now = System.currentTimeMillis()
        if (key == lastKey && now - lastAt < 3000) return
        lastKey = key; lastAt = now
        val a = clean(app, 40)
        val t = clean(title, 100)
        var b = clean(body, 500)
        // the link's lines are at most 600 bytes, so that one and its icon fit in the knob's buffer (with the newline)
        while (("N $a\t$t\t$b").toByteArray().size > 599 && b.isNotEmpty()) b = b.dropLast(1)
        var t2 = t
        while (("N $a\t$t2\t$b").toByteArray().size > 599 && t2.isNotEmpty()) t2 = t2.dropLast(1)
        val link = KnobLink.get(this)
        val ni = iconLine(sbn)
        if (ni != null) link.send(ni)
        link.send("N $a\t$t2\t$b")
    }

    /** The posting app's context (hidden API, needs no package-visibility permission); falls back to our own. */
    private fun pkgContext(sbn: StatusBarNotification): Context = try {
        StatusBarNotification::class.java.getMethod("getPackageContext", Context::class.java).invoke(sbn, this) as Context
    } catch (e: Throwable) {
        try { createPackageContext(sbn.packageName, 0) } catch (e2: Throwable) { this }
    }

    private fun label(sbn: StatusBarNotification): String {
        val pkg = sbn.packageName
        try {
            val c = pkgContext(sbn)
            return c.packageManager.getApplicationLabel(c.applicationInfo).toString()
        } catch (e: Exception) {}
        try {
            return packageManager.getApplicationLabel(packageManager.getApplicationInfo(pkg, 0)).toString()
        } catch (e: Exception) {}
        return pkg.substringAfterLast('.')
    }

    /** `NI <rgb565 hex> <base64 of 32x32 alpha mask>`, or null when there is no usable icon. */
    private fun iconLine(sbn: StatusBarNotification): String? = try {
        val icon = sbn.notification.smallIcon ?: return null
        val d = icon.loadDrawable(pkgContext(sbn)) ?: return null
        val bmp = Bitmap.createBitmap(32, 32, Bitmap.Config.ARGB_8888)
        val cv = Canvas(bmp)
        d.setBounds(2, 2, 30, 30)
        d.setTintList(null)
        d.draw(cv)
        val px = IntArray(32 * 32)
        bmp.getPixels(px, 0, 32, 0, 0, 32, 32)
        val mask = ByteArray(1024) { (px[it] ushr 24).toByte() }
        bmp.recycle()
        // a flat opaque square carries no shape
        val opaque = mask.count { it.toInt() and 0xFF >= 200 }
        if (opaque >= 28 * 28 - 8 || opaque == 0) null
        else "NI ${rgb565(sbn.notification.color)} ${Base64.encodeToString(mask, Base64.NO_WRAP)}"
    } catch (e: Throwable) { null }

    private fun rgb565(color: Int): String {
        var r = (color shr 16) and 0xFF; var g = (color shr 8) and 0xFF; var b = color and 0xFF
        if (color and 0xFFFFFF == 0) { r = 0xB4; g = 0x9C; b = 0xFF }
        val lum = (0.299 * r + 0.587 * g + 0.114 * b)
        if (lum < 120) {
            val f = (120 - lum) / (255 - lum)
            r += ((255 - r) * f).toInt(); g += ((255 - g) * f).toInt(); b += ((255 - b) * f).toInt()
        }
        val v = ((r shr 3) shl 11) or ((g shr 2) shl 5) or (b shr 3)
        return "%04x".format(v)
    }
}
