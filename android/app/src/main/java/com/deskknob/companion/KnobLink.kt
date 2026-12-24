package com.deskknob.companion

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.ParcelUuid
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.core.content.ContextCompat
import java.io.ByteArrayOutputStream
import java.util.UUID

/**
 * Bluetooth LE link to the Desk Knob: scan, bond, GATT connect, UART-style text lines.
 * All logic runs on the main thread (GATT callbacks are posted over); every GATT call is async,
 * and writes go through a one-at-a-time queue.
 */
@SuppressLint("MissingPermission")
@Suppress("DEPRECATION")
class KnobLink private constructor(context: Context) {
    companion object {
        @Volatile private var inst: KnobLink? = null
        fun get(context: Context): KnobLink =
            inst ?: synchronized(this) { inst ?: KnobLink(context.applicationContext).also { inst = it } }

        fun isPaired(context: Context): Boolean =
            context.getSharedPreferences("knob", Context.MODE_PRIVATE).getString("addr", null) != null

        fun hasConnectPermission(context: Context): Boolean =
            Build.VERSION.SDK_INT < 31 || ContextCompat.checkSelfPermission(context, Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED

        val SERVICE: UUID = UUID.fromString("6E400001-B5A3-F393-E0A9-E50E24DCCA9E")
        val CHAR: UUID = UUID.fromString("6E400002-B5A3-F393-E0A9-E50E24DCCA9E")
        val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
        val HID: ParcelUuid = ParcelUuid.fromString("00001812-0000-1000-8000-00805f9b34fb")
        const val NAME = "Desk Knob"

        fun neededPermissions(): Array<String> =
            if (Build.VERSION.SDK_INT >= 31)
                arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
            else arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
    }

    private val app = context.applicationContext
    private val h = Handler(Looper.getMainLooper())
    private val prefs = app.getSharedPreferences("knob", Context.MODE_PRIVATE)
    private val adapter: BluetoothAdapter? =
        (app.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager).adapter

    var status by mutableStateOf("Not paired")
        private set
    var ready by mutableStateOf(false)
        private set
    var paired by mutableStateOf(prefs.getString("addr", null) != null)
        private set
    var scanning by mutableStateOf(false)
        private set

    /** The knob's Wi-Fi and Bluetooth settings. */
    val settings = KnobSettings { send(it) }

    /** Called on the main thread for each complete line from the knob that is not about its settings. */
    var onLine: ((String) -> Unit)? = null
    /** Called on the main thread when the link becomes usable (true, after HELLO) or is lost (false). */
    var onReadyChange: ((Boolean) -> Unit)? = null

    private var started = false
    private var gatt: BluetoothGatt? = null
    private var ch: BluetoothGattCharacteristic? = null
    private var chunk = 20
    private var needRefresh = false

    // write queue
    private val queue = ArrayDeque<ByteArray>()
    private var cur: ByteArray? = null
    private var off = 0
    private var inflight = false
    private val rx = ByteArrayOutputStream()

    fun hasPermissions() = hasPerms()
    private fun hasPerms() = neededPermissions().all {
        ContextCompat.checkSelfPermission(app, it) == PackageManager.PERMISSION_GRANTED
    }

    private val reconnectRun = Runnable { connect() }
    private val setupWatchdog = Runnable {
        if (!ready) { status = "Setup timed out, retrying"; dropGatt(); scheduleReconnect(1500) }
    }
    private val writeWatchdog = Runnable { inflight = false; pump() }
    private val scanTimeout = Runnable {
        if (scanning) { stopScan(); status = "Knob not found. Turn on its pairing mode and try again." }
    }

    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            when (i.action) {
                BluetoothDevice.ACTION_BOND_STATE_CHANGED -> {
                    val d: BluetoothDevice = i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE) ?: return
                    if (d.address != pendingBond) return
                    val st = i.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.BOND_NONE)
                    val prev = i.getIntExtra(BluetoothDevice.EXTRA_PREVIOUS_BOND_STATE, BluetoothDevice.BOND_NONE)
                    if (st == BluetoothDevice.BOND_BONDED) {
                        pendingBond = null
                        prefs.edit().putString("addr", d.address).apply()
                        paired = true
                        status = "Paired. Connecting..."
                        if (started) connect()
                    } else if (st == BluetoothDevice.BOND_NONE && prev == BluetoothDevice.BOND_BONDING) {
                        pendingBond = null
                        status = "Pairing failed or was cancelled"
                    }
                }
                BluetoothAdapter.ACTION_STATE_CHANGED -> {
                    val st = i.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.STATE_OFF)
                    if (st == BluetoothAdapter.STATE_ON && started) connect()
                    if (st == BluetoothAdapter.STATE_OFF) { dropGatt(); status = "Bluetooth is off" }
                }
            }
        }
    }
    private var pendingBond: String? = null

    init {
        val f = IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED)
        f.addAction(BluetoothAdapter.ACTION_STATE_CHANGED)
        ContextCompat.registerReceiver(app, receiver, f, ContextCompat.RECEIVER_EXPORTED)
    }

    // ---- lifecycle ----

    /** Start connecting (idempotent). Called by the service and after permissions are granted. */
    fun start() {
        started = true
        connect()
    }

    /** Stop connecting and drop the link (service stopped). */
    fun stop() {
        started = false
        h.removeCallbacks(reconnectRun)
        stopScan()
        dropGatt()
        if (paired) status = "Stopped"
    }

    fun forget() {
        stop()
        prefs.edit().remove("addr").apply()
        paired = false
        status = "Forgotten. Also remove \"Desk Knob\" in the phone's Bluetooth settings."
    }

    // ---- pairing ----

    fun startPairing() {
        if (!hasPerms()) { status = "Bluetooth permission needed"; return }
        val a = adapter
        if (a == null || !a.isEnabled) { status = "Turn Bluetooth on first"; return }
        h.removeCallbacks(reconnectRun)
        dropGatt()
        val scanner = a.bluetoothLeScanner ?: run { status = "Bluetooth is not ready"; return }
        scanning = true
        status = "Looking for the knob... (turn on its pairing mode)"
        try {
            scanner.startScan(null, ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(), scanCb)
        } catch (e: Exception) {
            scanning = false; status = "Scan failed: ${e.message}"; return
        }
        h.postDelayed(scanTimeout, 30000)
    }

    private val scanCb = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, r: ScanResult) {
            val rec = r.scanRecord
            val name = rec?.deviceName ?: try { r.device.name } catch (e: SecurityException) { null }
            val hid = rec?.serviceUuids?.contains(HID) == true
            if (name == NAME || (hid && name.isNullOrBlank())) h.post { foundKnob(r.device) }
        }
        override fun onScanFailed(errorCode: Int) {
            h.post { scanning = false; status = "Scan failed (error $errorCode)" }
        }
    }

    private fun foundKnob(d: BluetoothDevice) {
        if (!scanning) return
        stopScan()
        when (d.bondState) {
            BluetoothDevice.BOND_BONDED -> {
                prefs.edit().putString("addr", d.address).apply()
                paired = true
                status = "Connecting..."
                connect()
            }
            BluetoothDevice.BOND_BONDING -> { pendingBond = d.address; status = "Pairing: compare the code on both screens" }
            else -> {
                pendingBond = d.address
                status = "Pairing: compare the code on both screens"
                if (!d.createBond()) { pendingBond = null; status = "Could not start pairing" }
            }
        }
    }

    private fun stopScan() {
        h.removeCallbacks(scanTimeout)
        if (!scanning) return
        scanning = false
        try { adapter?.bluetoothLeScanner?.stopScan(scanCb) } catch (_: Exception) {}
    }

    // ---- connection ----

    private fun scheduleReconnect(ms: Long) {
        h.removeCallbacks(reconnectRun)
        if (started && paired) h.postDelayed(reconnectRun, ms)
    }

    private fun connect() {
        if (!started || gatt != null || scanning) return
        val addr = prefs.getString("addr", null) ?: return
        if (!hasPerms()) { status = "Bluetooth permission needed"; return }
        val a = adapter
        if (a == null || !a.isEnabled) { status = "Turn Bluetooth on"; return }
        val dev = try { a.getRemoteDevice(addr) } catch (e: IllegalArgumentException) { return }
        if (dev.bondState != BluetoothDevice.BOND_BONDED) {
            status = "Not bonded any more. Add the knob again."
            return
        }
        status = "Connecting..."
        try {
            gatt = dev.connectGatt(app, true, gattCb, BluetoothDevice.TRANSPORT_LE)
        } catch (e: Exception) {
            status = "Connect failed: ${e.message}"
            scheduleReconnect(3000)
            return
        }
        h.removeCallbacks(setupWatchdog)
        h.postDelayed(setupWatchdog, 60000)
    }

    /** Close the GATT and reset link state. */
    private fun dropGatt() {
        h.removeCallbacks(setupWatchdog)
        h.removeCallbacks(writeWatchdog)
        val g = gatt
        gatt = null
        ch = null
        val wasUp = ready
        ready = false
        settings.clear()
        if (wasUp) onReadyChange?.invoke(false)
        queue.clear(); cur = null; off = 0; inflight = false
        rx.reset()
        chunk = 20
        if (g != null) {
            try { g.disconnect() } catch (_: Exception) {}
            try { g.close() } catch (_: Exception) {}
        }
    }

    private val gattCb = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, st: Int, newState: Int) {
            h.post {
                if (g !== gatt) { try { g.close() } catch (_: Exception) {}; return@post }
                if (newState == BluetoothProfile.STATE_CONNECTED && st == BluetoothGatt.GATT_SUCCESS) {
                    status = "Connected, setting up..."
                    h.removeCallbacks(setupWatchdog)
                    h.postDelayed(setupWatchdog, 20000)
                    if (!g.requestMtu(247)) discover(g)
                } else {
                    // status 133 and friends: close and start over
                    val wasReady = ready
                    dropGatt()
                    status = if (wasReady) "Disconnected, reconnecting..." else "Reconnecting (status $st)..."
                    if (st == 133 || st == 8 || st == 22) needRefresh = true
                    scheduleReconnect(if (st == 133) 3000 else 1500)
                }
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, st: Int) {
            h.post {
                if (g !== gatt) return@post
                if (st == BluetoothGatt.GATT_SUCCESS) chunk = (mtu - 3).coerceIn(20, 244)
                discover(g)
            }
        }

        override fun onServicesDiscovered(g: BluetoothGatt, st: Int) {
            h.post {
                if (g !== gatt) return@post
                val c = g.getService(SERVICE)?.getCharacteristic(CHAR)
                if (st != BluetoothGatt.GATT_SUCCESS || c == null) {
                    status = "Knob service not found, retrying"
                    needRefresh = true
                    dropGatt(); scheduleReconnect(2500)
                    return@post
                }
                ch = c
                g.setCharacteristicNotification(c, true)
                val d = c.getDescriptor(CCCD)
                if (d == null) { ready(g); return@post }
                enableNotifications(g, d, 0)
            }
        }

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, st: Int) {
            h.post {
                if (g !== gatt || ready) return@post
                if (st == BluetoothGatt.GATT_SUCCESS) ready(g)
                else { status = "Notifications failed (status $st)"; dropGatt(); scheduleReconnect(2500) }
            }
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, st: Int) {
            h.post { if (g === gatt) { inflight = false; h.removeCallbacks(writeWatchdog); pump() } }
        }

        @Deprecated("old callback")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            if (Build.VERSION.SDK_INT < 33) { val v = c.value ?: return; h.post { if (g === gatt) rxBytes(v) } }
        }

        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            h.post { if (g === gatt) rxBytes(value) }
        }
    }

    // Turn on the knob's notifications (the descriptor write). The newer call on Android 13 and up; if the stack is busy (it may be still
    // encrypting the link), try again a few times before giving up.
    private fun enableNotifications(g: BluetoothGatt, d: BluetoothGattDescriptor, attempt: Int) {
        val ok = try {
            if (Build.VERSION.SDK_INT >= 33) g.writeDescriptor(d, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) == BluetoothStatusCodes.SUCCESS
            else { d.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE; g.writeDescriptor(d) }
        } catch (e: Exception) { false }
        if (ok) return
        if (attempt < 6) {
            h.postDelayed({ if (g === gatt && !ready) enableNotifications(g, d, attempt + 1) }, 400)
        } else {
            status = "Could not enable notifications"; dropGatt(); scheduleReconnect(2500)
        }
    }

    private fun discover(g: BluetoothGatt) {
        if (Build.VERSION.SDK_INT >= 21) try { g.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH) } catch (_: Exception) {}
        if (needRefresh) {
            needRefresh = false
            try { g.javaClass.getMethod("refresh").invoke(g) } catch (_: Exception) {}
        }
        h.postDelayed({
            if (g === gatt && !g.discoverServices()) {
                status = "Service discovery failed"; dropGatt(); scheduleReconnect(2500)
            }
        }, 300)
    }

    private fun ready(g: BluetoothGatt) {
        h.removeCallbacks(setupWatchdog)
        ready = true
        status = "Connected"
        val model = Build.MODEL.replace('\n', ' ').take(60)
        send("HELLO $model")
        onReadyChange?.invoke(true)
    }

    // ---- receive ----

    private fun rxBytes(v: ByteArray) {
        for (b in v) {
            if (b == '\n'.code.toByte()) {
                val line = rx.toString("UTF-8").trim()
                rx.reset()
                if (line.isNotEmpty() && !settings.onLine(line)) onLine?.invoke(line)
            } else if (b != '\r'.code.toByte()) {
                rx.write(b.toInt())
            }
        }
        if (rx.size() > 1000) rx.reset()
    }

    // ---- send ----

    /** Queue a text line (newline added). Safe from any thread. */
    fun send(line: String) = sendBytes((line + "\n").toByteArray(Charsets.UTF_8))

    /** Queue one message; its bytes are never interleaved with another message's. */
    fun sendBytes(data: ByteArray) {
        h.post {
            if (!ready) return@post
            queue.addLast(data)
            pump()
        }
    }

    private fun pump() {
        if (inflight || !ready) return
        val g = gatt ?: return
        val c = ch ?: return
        if (cur == null) { cur = queue.removeFirstOrNull() ?: return; off = 0 }
        val m = cur!!
        val n = minOf(chunk, m.size - off)
        c.writeType = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
        val bytes = m.copyOfRange(off, off + n)
        val ok = try {
            if (Build.VERSION.SDK_INT >= 33) g.writeCharacteristic(c, bytes, BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE) == BluetoothStatusCodes.SUCCESS
            else { c.value = bytes; g.writeCharacteristic(c) }
        } catch (e: Exception) { false }
        if (ok) {
            inflight = true
            off += n
            if (off >= m.size) cur = null
            h.removeCallbacks(writeWatchdog)
            h.postDelayed(writeWatchdog, 1500)
        } else {
            h.postDelayed({ pump() }, 20)
        }
    }
}
