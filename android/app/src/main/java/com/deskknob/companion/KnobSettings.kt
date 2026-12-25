package com.deskknob.companion

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

data class Wifi(val on: Boolean, val state: Int, val network: String)
data class Paired(val address: String, val connected: Boolean, val name: String)
data class Bluetooth(val on: Boolean, val phoneMode: Boolean, val pairingLeft: Int)
data class Network(val name: String, val bars: Int, val locked: Boolean)
data class Report(val wifi: Wifi, val bluetooth: Bluetooth, val devices: List<Paired>)

/**
 * The knob's Wi-Fi and Bluetooth. The knob holds the settings: this shows its last report and asks it for changes,
 * which it answers with a new report. See docs/settings.md.
 */
class KnobSettings(private val send: (String) -> Unit) {
    var report by mutableStateOf<Report?>(null)
        private set
    var networks by mutableStateOf<List<Network>>(emptyList())
        private set
    var looking by mutableStateOf(false)
        private set

    /** What the phone's Easy Connect needs to send a network to the knob; null while there is nothing to show. */
    var easyCode by mutableStateOf<String?>(null)
        private set
    var easyWaiting by mutableStateOf(false)
        private set

    private var wifi: Wifi? = null
    private var bluetooth: Bluetooth? = null
    private val devices = mutableListOf<Paired>()
    private val found = mutableListOf<Network>()

    /** A line from the knob; false if it is not about these. */
    fun onLine(line: String): Boolean {
        if (line.startsWith("NET ")) {
            val f = line.substring(4).split("\t", limit = 2)
            val n = f[0].split(" ")
            if (f[0] == "easy") {
                easyWaiting = false
                easyCode = f.getOrNull(1)?.takeIf { it.startsWith("DPP:") }
            } else if (f[0] == "end") {
                networks = found.toList(); found.clear(); looking = false
            } else if (f.size == 2 && n.size == 2) {
                found += Network(f[1], n[0].toIntOrNull() ?: 1, n[1] == "1")
            }
            return true
        }
        if (!line.startsWith("CFG ")) return false
        val f = line.substring(4).split("\t")
        val n = f.getOrElse(1) { "" }.split(" ")
        val text = f.getOrElse(2) { "" }
        when (f[0]) {
            "wifi" -> { wifi = Wifi(n[0] == "1", n.getOrNull(1)?.toIntOrNull() ?: 0, text); devices.clear() }
            "bt" -> bluetooth = Bluetooth(n[0] == "1", n.getOrNull(1) == "1", n.getOrNull(2)?.toIntOrNull() ?: 0)
            "bond" -> devices += Paired(n[0], n.getOrNull(1) == "1", text)
            "end" -> {
                val w = wifi; val b = bluetooth
                if (w != null && b != null) report = Report(w, b, devices.toList())
                wifi = null; bluetooth = null; devices.clear()
            }
        }
        return true
    }

    /** The link was lost: nothing is known any more. */
    fun clear() {
        report = null; networks = emptyList(); looking = false; easyCode = null; easyWaiting = false
        wifi = null; bluetooth = null; devices.clear(); found.clear()
    }

    fun ask() = send("CFG?")
    fun setWifi(on: Boolean) = set("wifi", on)
    fun setPairing(on: Boolean) = set("pairing", on)
    fun setBluetooth(on: Boolean) = set("bt", on)
    fun forgetDevice(d: Paired) = send("SET unbond\t${d.address}")
    fun forgetNetwork() = send("WIFI")
    fun shareEasily() { easyCode = null; easyWaiting = true; send("SET easy\t1") }
    /** The phone's screen for it is closed. */
    fun sharedEasily(done: Boolean) { easyCode = null; easyWaiting = false; if (!done) send("SET easy\t0") }
    fun look() { looking = true; send("SET scan\t1") }
    fun lookedTooLong() { looking = false }

    /** False if the name or password can't be sent (too long, or a tab or new line in it). */
    fun join(name: String, password: String): Boolean {
        if (name.isEmpty() || (name + password).any { it in "\t\r\n" } || name.toByteArray().size > 32 || password.toByteArray().size > 63) return false
        send("WIFI $name\t$password")
        return true
    }

    private fun set(name: String, on: Boolean) = send("SET $name\t${if (on) 1 else 0}")
}
