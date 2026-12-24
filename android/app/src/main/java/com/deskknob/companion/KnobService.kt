package com.deskknob.companion

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat

/** Keeps the knob's BLE link alive (also with the app closed) and relays photos, media. */
class KnobService : Service() {
    companion object {
        const val CH_LINK = "link"
        const val ID_LINK = 1
        const val CH_CAM = "camera"
        const val ID_CAM = 3

        fun start(c: Context) {
            if (!KnobLink.isPaired(c) || !KnobLink.hasConnectPermission(c)) return
            try { ContextCompat.startForegroundService(c, Intent(c, KnobService::class.java)) } catch (_: Exception) {}
        }

        fun usageOk(c: Context): Boolean = try {
            val ops = c.getSystemService(android.app.AppOpsManager::class.java)
            ops.checkOpNoThrow(android.app.AppOpsManager.OPSTR_GET_USAGE_STATS, android.os.Process.myUid(), c.packageName) ==
                android.app.AppOpsManager.MODE_ALLOWED
        } catch (_: Exception) { false }

        fun stop(c: Context) { c.stopService(Intent(c, KnobService::class.java)) }

    }

    private lateinit var link: KnobLink
    private var relay: PhotoRelay? = null
    private var media: MediaRelay? = null

    override fun onCreate() {
        super.onCreate()
        val nm = getSystemService(NotificationManager::class.java)
        if (Build.VERSION.SDK_INT >= 26) {
            nm.createNotificationChannel(NotificationChannel(CH_LINK, "Knob connection", NotificationManager.IMPORTANCE_LOW))
        }
        if (Build.VERSION.SDK_INT >= 26)
            nm.createNotificationChannel(NotificationChannel(CH_CAM, "Open camera", NotificationManager.IMPORTANCE_HIGH))
        link = KnobLink.get(this)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val n = linkNotification(link.ready)
        if (Build.VERSION.SDK_INT >= 29)
            startForeground(ID_LINK, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        else startForeground(ID_LINK, n)
        if (media == null) media = MediaRelay(this, link)
        link.onReadyChange = { up ->
            getSystemService(NotificationManager::class.java).notify(ID_LINK, linkNotification(up))
            if (up) media?.resend()
        }
        link.onLine = { line -> if (line == "CAMOPEN") openCamera() else media?.onLine(line) }
        link.start()
        media?.start()
        if (relay == null) relay = PhotoRelay(this, link)
        relay?.start()
        return START_STICKY
    }

    override fun onDestroy() {
        link.onReadyChange = null
        link.onLine = null
        link.stop()
        relay?.stop(); relay = null
        media?.stop(); media = null
        super.onDestroy()
    }

    override fun onBind(i: Intent?): IBinder? = null

    private fun linkNotification(up: Boolean): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        return NotificationCompat.Builder(this, CH_LINK)
            .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
            .setContentTitle(if (up) "Connected to Desk Knob" else "Looking for Desk Knob")
            .setOngoing(true).setSilent(true).setShowWhen(false)
            .setPriority(NotificationCompat.PRIORITY_LOW)
            .setContentIntent(open)
            .build()
    }

    private fun cameraInForeground(): Boolean {
        if (!usageOk(this)) return false
        return try {
            val cams = packageManager.queryIntentActivities(Intent(android.provider.MediaStore.INTENT_ACTION_STILL_IMAGE_CAMERA), 0)
                .map { it.activityInfo.packageName }.toSet()
            val def = packageManager.resolveActivity(Intent(android.provider.MediaStore.INTENT_ACTION_STILL_IMAGE_CAMERA), 0)?.activityInfo?.packageName
            val now = System.currentTimeMillis()
            val ev = getSystemService(android.app.usage.UsageStatsManager::class.java).queryEvents(now - 10000, now)
            val e = android.app.usage.UsageEvents.Event()
            var top: String? = null
            while (ev.hasNextEvent()) {
                ev.getNextEvent(e)
                if (e.eventType == android.app.usage.UsageEvents.Event.ACTIVITY_RESUMED) top = e.packageName
                else if (e.eventType == android.app.usage.UsageEvents.Event.ACTIVITY_PAUSED && e.packageName == top) top = null
            }
            top != null && (top == def || top in cams)
        } catch (_: Exception) { false }
    }

    /** Launch the default camera app; an already-open one just comes to the front. */
    private fun openCamera() {
        if (cameraInForeground()) { link.send("CAMREADY"); return }
        link.send("CAMLAUNCHED")
        val i = Intent(android.provider.MediaStore.INTENT_ACTION_STILL_IMAGE_CAMERA).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        if (android.provider.Settings.canDrawOverlays(this)) {
            try { startActivity(i); return } catch (_: Exception) {}
        }
        val pi = PendingIntent.getActivity(this, 2, i, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        val n = NotificationCompat.Builder(this, CH_CAM)
            .setSmallIcon(android.R.drawable.ic_menu_camera)
            .setContentTitle("Open camera")
            .setContentText("The Desk Knob camera page is open. Tap to open the camera.")
            .setPriority(NotificationCompat.PRIORITY_HIGH)
            .setCategory(NotificationCompat.CATEGORY_RECOMMENDATION)
            .setAutoCancel(true)
            .setContentIntent(pi)
            .build()
        getSystemService(NotificationManager::class.java).notify(ID_CAM, n)
    }
}
