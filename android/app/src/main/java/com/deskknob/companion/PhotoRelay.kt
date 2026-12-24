package com.deskknob.companion

import android.content.ContentResolver
import android.content.ContentUris
import android.content.Context
import android.database.ContentObserver
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Matrix
import android.media.ExifInterface
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.provider.MediaStore
import androidx.core.content.ContextCompat
import java.io.ByteArrayOutputStream

/** Watches MediaStore for new photos (from any camera app) and sends each one to the knob as a 360x360 JPEG. */
class PhotoRelay(private val ctx: Context, private val link: KnobLink) {
    private val prefs = ctx.getSharedPreferences("knob", Context.MODE_PRIVATE)
    private val thread = HandlerThread("photo-relay").also { it.start() }
    private val work = Handler(thread.looper)
    private val sent = LinkedHashSet<Long>()
    private val tries = HashMap<Long, Int>()
    private var registered = false

    private val observer = object : ContentObserver(work) {
        override fun onChange(selfChange: Boolean) { scan() }
        override fun onChange(selfChange: Boolean, uri: Uri?) { scan() }
    }

    fun start() {
        if (registered || !hasReadPermission(ctx)) return
        registered = true
        ctx.contentResolver.registerContentObserver(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, true, observer)
    }

    fun stop() {
        if (registered) ctx.contentResolver.unregisterContentObserver(observer)
        registered = false
        thread.quitSafely()
    }

    private fun scan() {
        if (!hasReadPermission(ctx)) return
        val cr = ctx.contentResolver
        val cutoff = System.currentTimeMillis() / 1000 - 20
        val cols = mutableListOf(MediaStore.Images.Media._ID, MediaStore.Images.Media.DATE_ADDED)
        if (Build.VERSION.SDK_INT >= 29) { cols += MediaStore.Images.Media.IS_PENDING; cols += MediaStore.Images.Media.RELATIVE_PATH }
        val ids = ArrayList<Long>()
        try {
            cr.query(
                MediaStore.Images.Media.EXTERNAL_CONTENT_URI, cols.toTypedArray(),
                "${MediaStore.Images.Media.DATE_ADDED} >= ?", arrayOf(cutoff.toString()),
                "${MediaStore.Images.Media.DATE_ADDED} ASC"
            )?.use { c ->
                while (c.moveToNext()) {
                    if (Build.VERSION.SDK_INT >= 29) {
                        if (c.getInt(2) != 0) continue
                        val path = c.getString(3) ?: ""
                        if (path.contains("Screenshots", true) || path.contains("Download", true)) continue
                    }
                    ids += c.getLong(0)
                }
            }
        } catch (e: Exception) { return }
        val fresh = ids.filter { it !in sent }
        if (fresh.isEmpty()) return
        sent.addAll(fresh.dropLast(1)) // several at once: only the newest is sent
        val id = fresh.last()
        val uri = ContentUris.withAppendedId(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, id)
        val jpg = try { thumb(cr, uri) } catch (e: Exception) { null }
        if (jpg == null) {
            val n = (tries[id] ?: 0) + 1 // maybe still being written: retry a few times
            tries[id] = n
            if (n >= 5) sent.add(id) else work.postDelayed({ scan() }, 700)
            return
        }
        sent.add(id)
        while (sent.size > 200) sent.remove(sent.first())
        Handler(Looper.getMainLooper()).post {
            if (!link.ready) return@post
            prefs.edit().putString("last_uri", uri.toString()).apply()
            link.sendBytes("PHOTO ${jpg.size}\n".toByteArray() + jpg)
        }
    }

    private fun thumb(cr: ContentResolver, uri: Uri): ByteArray? {
        val b = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        cr.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, b) }
        if (b.outWidth <= 0 || b.outHeight <= 0) return null
        var s = 1
        while (minOf(b.outWidth, b.outHeight) / (s * 2) >= 360) s *= 2
        val bmp = cr.openInputStream(uri)?.use { BitmapFactory.decodeStream(it, null, BitmapFactory.Options().apply { inSampleSize = s }) }
            ?: return null
        val rot = cr.openInputStream(uri)?.use {
            when (ExifInterface(it).getAttributeInt(ExifInterface.TAG_ORIENTATION, 1)) {
                ExifInterface.ORIENTATION_ROTATE_90 -> 90
                ExifInterface.ORIENTATION_ROTATE_180 -> 180
                ExifInterface.ORIENTATION_ROTATE_270 -> 270
                else -> 0
            }
        } ?: 0
        return squareJpeg(bmp, rot)
    }

    private fun squareJpeg(src: Bitmap, rotation: Int): ByteArray {
        val r = if (rotation != 0) Bitmap.createBitmap(src, 0, 0, src.width, src.height, Matrix().apply { postRotate(rotation.toFloat()) }, true) else src
        val side = minOf(r.width, r.height)
        val sq = Bitmap.createBitmap(r, (r.width - side) / 2, (r.height - side) / 2, side, side)
        val out = Bitmap.createScaledBitmap(sq, 360, 360, true)
        var q = 70
        while (true) {
            val bo = ByteArrayOutputStream()
            out.compress(Bitmap.CompressFormat.JPEG, q, bo)
            if (bo.size() <= 59000 || q <= 20) return bo.toByteArray()
            q -= 10
        }
    }

    companion object {
        fun readPermission() =
            if (Build.VERSION.SDK_INT >= 33) android.Manifest.permission.READ_MEDIA_IMAGES
            else android.Manifest.permission.READ_EXTERNAL_STORAGE

        fun hasReadPermission(c: Context) =
            ContextCompat.checkSelfPermission(c, readPermission()) == android.content.pm.PackageManager.PERMISSION_GRANTED
    }
}
