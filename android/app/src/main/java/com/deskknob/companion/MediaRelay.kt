package com.deskknob.companion

import android.content.ComponentName
import android.content.Context
import android.media.MediaMetadata
import android.media.session.MediaController
import android.media.session.MediaSessionManager
import android.media.session.PlaybackState
import android.os.Handler
import android.os.Looper
import android.os.SystemClock

/** Relays the phone's now-playing state to the knob and applies its transport commands. Main thread only. */
class MediaRelay(private val ctx: Context, private val link: KnobLink) {
    private val h = Handler(Looper.getMainLooper())
    private val msm = ctx.getSystemService(Context.MEDIA_SESSION_SERVICE) as MediaSessionManager
    private val listener = ComponentName(ctx, NotifListener::class.java)
    private var controllers = emptyList<MediaController>()
    private var current: MediaController? = null
    private var lastM = ""
    private var running = false

    private val sessionsCb = MediaSessionManager.OnActiveSessionsChangedListener { refresh(false) }
    private val cb = object : MediaController.Callback() {
        override fun onMetadataChanged(metadata: MediaMetadata?) { refresh(false) }
        override fun onPlaybackStateChanged(state: PlaybackState?) { refresh(false) }
    }
    private val tick = object : Runnable {
        override fun run() {
            if (!running) return
            if (current?.playbackState?.state == PlaybackState.STATE_PLAYING) sendJ()
            h.postDelayed(this, 5000)
        }
    }

    /** Needs notification access; safe to call again after it is granted. */
    fun start() {
        if (running) { refresh(true); return }
        try {
            msm.addOnActiveSessionsChangedListener(sessionsCb, listener, h)
        } catch (e: SecurityException) { return }
        running = true
        refresh(true)
        h.postDelayed(tick, 5000)
    }

    fun stop() {
        if (!running) return
        running = false
        h.removeCallbacks(tick)
        try { msm.removeOnActiveSessionsChangedListener(sessionsCb) } catch (_: Exception) {}
        controllers.forEach { it.unregisterCallback(cb) }
        controllers = emptyList(); current = null
    }

    /** Link came up: tell the knob what is playing. */
    fun resend() { if (running) refresh(true) else start() }

    private fun title(c: MediaController) = c.metadata?.getString(MediaMetadata.METADATA_KEY_TITLE)
    private fun hasTrack(c: MediaController): Boolean {
        val s = c.playbackState?.state
        return !title(c).isNullOrBlank() && (s == PlaybackState.STATE_PLAYING || s == PlaybackState.STATE_PAUSED || s == PlaybackState.STATE_BUFFERING)
    }

    private fun refresh(force: Boolean) {
        val list = try { msm.getActiveSessions(listener) } catch (e: SecurityException) { return }
        if (list.map { it.sessionToken } != controllers.map { it.sessionToken }) {
            controllers.forEach { it.unregisterCallback(cb) }
            controllers = list
            controllers.forEach { it.registerCallback(cb, h) }
        }
        val pick = controllers.filter { hasTrack(it) }
            .maxByOrNull { (if (it.playbackState?.state == PlaybackState.STATE_PLAYING) 2 else 0) + (if (it === current) 1 else 0) }
        current = pick
        val m = if (pick == null) "M \t" else {
            val md = pick.metadata
            val artist = md?.getString(MediaMetadata.METADATA_KEY_ARTIST) ?: md?.getString(MediaMetadata.METADATA_KEY_ALBUM_ARTIST) ?: ""
            "M ${clean(title(pick) ?: "", 120)}\t${clean(artist, 120)}"
        }
        val changedM = m != lastM
        if (changedM || force) { lastM = m; link.send(m) }
        if (pick == null) { if (changedM || force) link.send("J -1 0 0 0 0") } else sendJ()
    }

    private fun sendJ() {
        val c = current ?: return
        val st = c.playbackState ?: return
        val playing = st.state == PlaybackState.STATE_PLAYING
        var pos = st.position
        if (pos < 0) pos = -1 else if (playing) pos += ((SystemClock.elapsedRealtime() - st.lastPositionUpdateTime) * st.playbackSpeed).toLong()
        val len = (c.metadata?.getLong(MediaMetadata.METADATA_KEY_DURATION) ?: 0L).coerceAtLeast(0L)
        val at = if (pos < 0) -1 else (if (len > 0) minOf(pos, len) else pos) / 1000
        val seek = if (st.actions and PlaybackState.ACTION_SEEK_TO != 0L) 1 else 0
        link.send("J $at ${len / 1000} ${if (playing) 1 else 0} $seek 0")
    }

    /** `MEDIA play|next|previous` and `SEEK <seconds>` from the knob. */
    fun onLine(line: String) {
        val c = current ?: return
        val t = c.transportControls
        when {
            line == "MEDIA play" -> if (c.playbackState?.state == PlaybackState.STATE_PLAYING) t.pause() else t.play()
            line == "MEDIA next" -> t.skipToNext()
            line == "MEDIA previous" -> t.skipToPrevious()
            line.startsWith("SEEK ") -> line.substring(5).trim().toLongOrNull()?.let { t.seekTo(it * 1000) }
            else -> return
        }
        h.postDelayed({ refresh(false) }, 300)
    }
}

/** Single line of text for the knob: no tabs or newlines, at most [max] characters. */
fun clean(s: String, max: Int): String {
    val t = s.replace(Regex("[\\t\\r\\n]+"), " ").trim()
    if (t.length <= max) return t
    var e = max
    if (Character.isHighSurrogate(t[e - 1])) e--
    return t.substring(0, e)
}
