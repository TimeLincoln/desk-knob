package com.deskknob.companion

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.provider.Settings
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat

class MainActivity : ComponentActivity() {
    private lateinit var link: KnobLink
    private var inFront by mutableStateOf(false)
    private var tick by mutableIntStateOf(0) // bumped on resume so the checklist re-reads the system state

    private fun granted(p: String) = ContextCompat.checkSelfPermission(this, p) == PackageManager.PERMISSION_GRANTED
    private fun btOk() = link.hasPermissions()
    private fun photosOk() = PhotoRelay.hasReadPermission(this)
    private fun notifPermOk() = Build.VERSION.SDK_INT < 33 || granted(Manifest.permission.POST_NOTIFICATIONS)
    private fun batteryOk() = getSystemService(PowerManager::class.java).isIgnoringBatteryOptimizations(packageName)
    private fun listenerOk() = packageName in (Settings.Secure.getString(contentResolver, "enabled_notification_listeners") ?: "")

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        link = KnobLink.get(this)
        setContent {
            MaterialTheme(colorScheme = darkColorScheme(primary = Color(0xFFFFA726), background = Color.Black, surface = Color(0xFF121212))) {
                Surface(Modifier.fillMaxSize(), color = Color.Black) { Home() }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        tick++
        inFront = true
        KnobService.start(this)
    }

    override fun onPause() {
        inFront = false
        super.onPause()
    }

    @Composable
    private fun Home() {
        @Suppress("UNUSED_EXPRESSION") tick
        val perms = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
            tick++; KnobService.start(this)
        }
        val settings = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { tick++ }
        // when pairing completes (or a permission arrives) make sure the service runs
        LaunchedEffect(link.paired, tick) { if (link.paired) KnobService.start(this@MainActivity) }

        Column(
            Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(24.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
            horizontalAlignment = Alignment.CenterHorizontally
        ) {
            Text("Desk Knob", fontSize = 32.sp, color = MaterialTheme.colorScheme.primary)
            val state = when {
                link.ready -> "Connected"
                link.scanning -> "Searching for the knob..."
                link.paired -> "Searching"
                else -> "No knob added"
            }
            Text(state, fontSize = 20.sp, color = if (link.ready) Color(0xFF66BB6A) else Color.White)
            Text(link.status, fontSize = 13.sp, color = Color.Gray)
            Button(onClick = {
                if (btOk()) link.startPairing() else perms.launch(KnobLink.neededPermissions())
            }, enabled = !link.scanning) { Text(if (link.paired) "Add another knob" else "Add the knob") }
            if (link.paired) OutlinedButton(onClick = { KnobService.stop(this@MainActivity); link.forget() }) { Text("Forget the knob") }

            if (link.ready) SettingsSection(link.settings, inFront)

            Text("Permissions", fontSize = 18.sp, modifier = Modifier.padding(top = 12.dp))
            Text("The app only relays between the phone and the knob. It keeps working with the app closed.", fontSize = 13.sp, color = Color.Gray)
            Item("Bluetooth", "Find and talk to the knob.", btOk()) { perms.launch(KnobLink.neededPermissions()) }
            Item("Photos", "See new photos from your camera app to show them on the knob.", photosOk()) {
                perms.launch(arrayOf(PhotoRelay.readPermission()))
            }
            if (Build.VERSION.SDK_INT >= 33)
                Item("Notifications", "Show \"Connected to Desk Knob\".", notifPermOk()) {
                    perms.launch(arrayOf(Manifest.permission.POST_NOTIFICATIONS))
                }
            Item("Notification access", "Send your phone's notifications and the playing music to the knob.", listenerOk()) {
                settings.launch(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))
            }
            Item("Display over other apps", "Lets the knob open the phone's camera app when its Camera page opens. Without it you get an \"Open camera\" notification to tap.", Settings.canDrawOverlays(this@MainActivity)) {
                settings.launch(Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION, Uri.parse("package:$packageName")))
            }
            Item("Usage access", "Lets the app see whether the camera is already open, so the shutter button doesn't reopen it.", KnobService.usageOk(this@MainActivity)) {
                settings.launch(Intent(Settings.ACTION_USAGE_ACCESS_SETTINGS))
            }
            Item("Unrestricted battery", "Stops Android from putting the connection to sleep.", batteryOk()) {
                settings.launch(Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:$packageName")))
            }
        }
    }

    @Composable
    private fun Item(title: String, why: String, ok: Boolean, grant: () -> Unit) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Column(Modifier.weight(1f)) {
                Text(title, fontSize = 16.sp, color = if (ok) Color(0xFF66BB6A) else Color.White)
                Text(why, fontSize = 12.sp, color = Color.Gray)
            }
            if (ok) Text("OK", color = Color(0xFF66BB6A)) else Button(onClick = grant) { Text("Grant") }
        }
    }
}
