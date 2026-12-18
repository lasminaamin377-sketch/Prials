package id.alsamgr

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.util.Locale

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val alsa = Alsa(applicationContext)
        setContent {
            MaterialTheme(colorScheme = if (isSystemInDarkTheme()) darkColorScheme() else lightColorScheme()) {
                Surface(Modifier.fillMaxSize()) { Screen(alsa) }
            }
        }
    }
}

private val SRC = (1..8).map { "out$it" } + listOf("hw:0,8", "hw:0,9", "hw:0,10", "hw:0,11", "hw:0,12")
private val DST = (1..8).map { "in$it" } + listOf("hw:0,0", "hw:0,1", "hw:0,2", "hw:0,3", "hw:0,4", "hw:0,6", "hw:0,7")
private val RATES = listOf("44100", "48000", "96000")
private val PERIODS = listOf("64", "128", "256", "480", "512", "1024")
private val NPERS = listOf("2", "3", "4")
@Composable
fun Screen(alsa: Alsa) {
    val scope = rememberCoroutineScope()
    val routes = remember { mutableStateListOf<Pair<String, String>>().apply { addAll(alsa.loadRoutes()) } }
    var cfg by remember { mutableStateOf(alsa.loadEngine()) }
    var pre by remember { mutableStateOf(alsa.loadPre()) }
    var info by remember { mutableStateOf(Info()) }
    var auto by remember { mutableStateOf(false) }
    var busy by remember { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        auto = withContext(Dispatchers.IO) { alsa.autostart() }
        while (true) {
            info = withContext(Dispatchers.IO) { alsa.status() }
            delay(3000)
        }
    }

    fun act(block: () -> Unit) {
        if (busy) return
        busy = true
        scope.launch(Dispatchers.IO) {
            alsa.save(routes.toList(), pre, cfg)
            block()
            val i = alsa.status()
            withContext(Dispatchers.Main) { info = i; busy = false }
        }
    }

    val latencyMs = (cfg.period * cfg.nper * 1000.0) / cfg.rate

    Column(
        Modifier.fillMaxSize().statusBarsPadding().verticalScroll(rememberScrollState()).padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp)
    ) {
        Text("AlsaMgr Pro  (ASIO Matrix)", fontSize = 20.sp)
        Text(
            (if (info.running) "● Engine aktif" else "○ Engine berhenti") +
                (if (!info.loopback) "   ⚠ kartu Loopback tidak ada" else ""),
            color = if (info.running) Color(0xFF2E9E4F) else Color.Gray
        )
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Button(onClick = { act { alsa.start() } }, enabled = !busy) { Text("Start") }
            OutlinedButton(onClick = { act { alsa.stop() } }, enabled = !busy) { Text("Stop") }
            FilledTonalButton(onClick = { act { alsa.apply() } }, enabled = !busy) { Text("Apply") }
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Switch(checked = auto, onCheckedChange = {
                auto = it
                scope.launch(Dispatchers.IO) { alsa.setAutostart(it) }
            })
            Spacer(Modifier.width(8.dp))
            Text("Mulai otomatis saat boot (Magisk service.d)")
        }

        HorizontalDivider()
        Text("ASIO Engine Settings (Latensi: ${String.format(Locale.US, "%.1f", latencyMs)} ms)", fontSize = 16.sp)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            PortField("Rate", cfg.rate.toString(), RATES, Modifier.weight(1f)) {
                cfg = cfg.copy(rate = it.toIntOrNull() ?: 48000)
            }
            PortField("Buffer", cfg.period.toString(), PERIODS, Modifier.weight(1f)) {
                cfg = cfg.copy(period = it.toIntOrNull() ?: 256)
            }
            PortField("Periods", cfg.nper.toString(), NPERS, Modifier.weight(0.8f)) {
                cfg = cfg.copy(nper = it.toIntOrNull() ?: 2)
            }
        }

        HorizontalDivider()
        Text("Matrix Patchbay (sumber → tujuan)", fontSize = 16.sp)
        routes.forEachIndexed { i, r ->
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                PortField("src", r.first, SRC, Modifier.weight(1f)) { routes[i] = routes[i].copy(first = it) }
                Text("→")
                PortField("dst", r.second, DST, Modifier.weight(1f)) { routes[i] = routes[i].copy(second = it) }
                TextButton(onClick = { routes.removeAt(i) }) { Text("✕") }
            }
            info.rows["${r.first.trim()} ${r.second.trim()}"]?.let {
                Text(it, fontSize = 12.sp, fontFamily = FontFamily.Monospace,
                    color = if (it.startsWith("RUN")) Color(0xFF2E9E4F) else Color(0xFFD9822B))
            }
        }
        OutlinedButton(onClick = { routes.add("out1" to "hw:0,0") }) { Text("+ Tambah route") }
        Text(
            "Mendukung Multi-Routing (misal out1 → hw:0,0 dan out2 → hw:0,0 bersamaan tanpa Device Busy).",
            fontSize = 12.sp, color = Color.Gray
        )

        HorizontalDivider()
        Text("Mixer / pre-script (root)", fontSize = 16.sp)
        OutlinedTextField(
            value = pre, onValueChange = { pre = it },
            modifier = Modifier.fillMaxWidth().heightIn(min = 120.dp),
            textStyle = androidx.compose.ui.text.TextStyle(fontFamily = FontFamily.Monospace, fontSize = 12.sp)
        )
    }
}

@Composable
fun PortField(label: String, value: String, options: List<String>, modifier: Modifier, onChange: (String) -> Unit) {
    var open by remember { mutableStateOf(false) }
    Box(modifier) {
        OutlinedTextField(
            value = value, onValueChange = onChange, label = { Text(label) }, singleLine = true,
            modifier = Modifier.fillMaxWidth(),
            trailingIcon = { TextButton(onClick = { open = true }) { Text("▾") } }
        )
        DropdownMenu(expanded = open, onDismissRequest = { open = false }) {
            options.forEach { o -> DropdownMenuItem(text = { Text(o) }, onClick = { onChange(o); open = false }) }
        }
    }
}
