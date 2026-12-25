package com.deskknob.companion

import android.Manifest
import android.content.Intent
import android.provider.Settings
import android.app.Activity
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.PickVisualMediaRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

private class Question(val title: String, val text: String, val verb: String, val action: () -> Unit)

/** The knob's Wi-Fi and Bluetooth, shown while it is connected. */
@Composable
fun SettingsSection(s: KnobSettings, visible: Boolean) {
    LaunchedEffect(visible) { while (visible) { s.ask(); delay(3000) } }
    LaunchedEffect(s.looking) { if (s.looking) { delay(20000); s.lookedTooLong() } }
    val r = s.report ?: return
    var question by remember { mutableStateOf<Question?>(null) }
    var joining by remember { mutableStateOf<Network?>(null) } // an empty name: one to type

    var problem by remember { mutableStateOf("") }
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val phoneNetwork = {
        scope.launch {
            val name = PhoneWifi.current(context)
            if (name == null) problem = "The phone's network can't be read. It has to be on Wi-Fi, with location turned on and precise location allowed for this app."
            else { problem = ""; joining = Network(name, 0, true) }
        }
        Unit
    }
    val allowed = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { phoneNetwork() }
    val picture = rememberLauncherForActivityResult(ActivityResultContracts.PickVisualMedia()) { uri ->
        if (uri != null) scope.launch {
            val code = withContext(Dispatchers.IO) { PhoneWifi.fromPicture(context, uri) }
            if (code == null) problem = "No Wi-Fi code found in that picture."
            else {
                problem = ""
                question = Question("Join ${code.name}?", "The knob gets this network and its password. You can delete the screenshot afterwards: it shows the password to anyone who sees it.", "Join") {
                    if (!s.join(code.name, code.password)) problem = "That name or password can't be used."
                }
            }
        }
    }

    val easily = remember { PhoneWifi.canShareEasily(context) }
    val sharing = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        val done = result.resultCode == Activity.RESULT_OK
        problem = if (done) "" else "The network was not sent."
        s.sharedEasily(done)
    }
    LaunchedEffect(s.easyCode) {
        s.easyCode?.let { code ->
            runCatching { sharing.launch(Intent(Settings.ACTION_PROCESS_WIFI_EASY_CONNECT_URI, Uri.parse(code))) }
                .onFailure { problem = "This phone can't share its Wi-Fi this way."; s.sharedEasily(false) }
        }
    }
    LaunchedEffect(s.easyWaiting) { if (s.easyWaiting) { delay(15000); s.sharedEasily(false); problem = "The knob did not answer. It may need newer firmware." } }

    Text("Knob Wi-Fi", fontSize = 18.sp, modifier = Modifier.padding(top = 12.dp))
    val state = if (!r.wifi.on) "Off" else when (r.wifi.state) {
        1 -> "No network chosen"; 2 -> "Connecting"; 3 -> "Connected"; 4 -> "Can't connect"; else -> "Off"
    }
    Line("Wi-Fi", "$state. Gives the knob its own time and weather.") { Switch(r.wifi.on, onCheckedChange = s::setWifi) }
    if (r.wifi.on) {
        if (r.wifi.network.isNotEmpty())
            Line(r.wifi.network, if (r.wifi.state == 3) "Connected" else "Saved on the knob") {
                OutlinedButton(onClick = {
                    question = Question("Forget this network?", "The knob will forget \"${r.wifi.network}\" and its password.", "Forget", s::forgetNetwork)
                }) { Text("Forget") }
            }
        s.networks.filter { it.name != r.wifi.network }.forEach { n ->
            Line(n.name, (if (n.locked) "Password" else "Open") + (if (n.bars == 1) ", weak" else "")) {
                OutlinedButton(onClick = { if (n.locked) joining = n else s.join(n.name, "") }) { Text("Join") }
            }
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            OutlinedButton(onClick = s::look, enabled = !s.looking) { Text(if (s.looking) "Looking..." else "Look for networks") }
            OutlinedButton(onClick = { joining = Network("", 0, true) }) { Text("Other") }
        }
        if (easily) Line("Share from this phone", "Choose one of the phone's networks. The phone sends it to the knob itself; this app doesn't see the password.") {
            OutlinedButton(onClick = { problem = ""; s.shareEasily() }, enabled = !s.easyWaiting) { Text(if (s.easyWaiting) "Starting..." else "Share") }
        } else {
        Line("This phone's Wi-Fi", "Fills in the name. Android keeps the password to itself, so that is typed once.") {
            OutlinedButton(onClick = { allowed.launch(arrayOf(Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION)) }) { Text("Use") }
        }
        Line("Copy a saved network", "In the phone's Wi-Fi settings open a network, choose Share, and take a screenshot of the code. Then pick it here.") {
            Column {
                OutlinedButton(onClick = { runCatching { context.startActivity(Intent(Settings.ACTION_WIFI_SETTINGS)) } }) { Text("Settings") }
                OutlinedButton(onClick = { picture.launch(PickVisualMediaRequest(ActivityResultContracts.PickVisualMedia.ImageOnly)) }) { Text("Pick") }
            }
        }
        }
        if (problem.isNotEmpty()) Text(problem, fontSize = 12.sp, color = Color(0xFFD05050))
        Text("The knob can only join 2.4 GHz networks.", fontSize = 12.sp, color = Color.Gray)
    }

    Text("Knob Bluetooth", fontSize = 18.sp, modifier = Modifier.padding(top = 12.dp))
    Line("Bluetooth", "This app reaches the knob through it.") {
        Switch(r.bluetooth.on, onCheckedChange = { on ->
            if (on) s.setBluetooth(true)
            else question = Question("Turn off the knob's Bluetooth?", "The phone loses the knob. You can only turn it on again on the knob or from a computer over USB.", "Turn off") { s.setBluetooth(false) }
        })
    }
    val left = r.bluetooth.pairingLeft
    Line("Pairing mode", if (left > 0) "Visible for %d:%02d. Accept on the knob.".format(left / 60, left % 60) else "Lets another phone or computer find the knob.") {
        Switch(left > 0, onCheckedChange = s::setPairing)
    }
    r.devices.forEach { d ->
        val name = d.name.ifEmpty { d.address }
        Line(name, if (d.connected) "Connected: this phone" else "Paired") {
            if (!d.connected) OutlinedButton(onClick = {
                question = Question("Forget this device?", "\"$name\" has to be paired again to use the knob.", "Forget") { s.forgetDevice(d) }
            }) { Text("Forget") }
        }
    }

    question?.let { q ->
        AlertDialog(
            onDismissRequest = { question = null }, title = { Text(q.title) }, text = { Text(q.text) },
            confirmButton = { TextButton(onClick = { q.action(); question = null }) { Text(q.verb) } },
            dismissButton = { TextButton(onClick = { question = null }) { Text("Cancel") } })
    }
    joining?.let { n -> JoinDialog(n, s) { joining = null } }
}

@Composable
private fun JoinDialog(n: Network, s: KnobSettings, close: () -> Unit) {
    var name by remember { mutableStateOf(n.name) }
    var password by remember { mutableStateOf("") }
    var refused by remember { mutableStateOf(false) }
    AlertDialog(
        onDismissRequest = close,
        title = { Text(if (n.name.isEmpty()) "Join a network" else "Join ${n.name}") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                if (n.name.isEmpty()) OutlinedTextField(name, { name = it }, label = { Text("Network name") }, singleLine = true)
                OutlinedTextField(password, { password = it }, label = { Text("Password") }, singleLine = true, visualTransformation = PasswordVisualTransformation())
                Text(if (refused) "That name or password can't be used." else "It is kept on the knob and sent to nobody else.", fontSize = 12.sp, color = Color.Gray)
            }
        },
        confirmButton = { TextButton(onClick = { if (s.join(name, password)) close() else refused = true }) { Text("Join") } },
        dismissButton = { TextButton(onClick = close) { Text("Cancel") } })
}

@Composable
private fun Line(title: String, about: String, control: @Composable () -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        Column(Modifier.weight(1f)) {
            Text(title, fontSize = 16.sp)
            Text(about, fontSize = 12.sp, color = Color.Gray)
        }
        control()
    }
}
