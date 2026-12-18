package id.alsamgr

import android.content.Context
import java.io.File

object Sh {
    fun su(cmd: String): String = try {
        val p = ProcessBuilder("su", "-c", cmd).redirectErrorStream(true).start()
        val out = p.inputStream.bufferedReader().readText()
        p.waitFor()
        out
    } catch (e: Exception) {
        "ERR:" + e.message
    }
}

data class EngineCfg(
    val rate: Int = 48000,
    val period: Int = 256,
    val nper: Int = 2
)

data class Info(
    val running: Boolean = false,
    val loopback: Boolean = false,
    val rows: Map<String, String> = emptyMap(),
)

class Alsa(private val ctx: Context) {
    private val d = "/data/adb/alsamgr"
    private val svc = "/data/adb/service.d/alsamgr.sh"
    private val routesFile = File(ctx.filesDir, "routes.conf")
    private val engineFile = File(ctx.filesDir, "engine.conf")
    private val preFile = File(ctx.filesDir, "pre.sh")
    private val svcFile = File(ctx.filesDir, "alsamgr.sh")

    fun loadEngine(): EngineCfg {
        if (!engineFile.exists()) return EngineCfg()
        var rate = 48000; var period = 256; var nper = 2
        engineFile.readLines().forEach {
            val p = it.split("=")
            if (p.size == 2) when (p[0].trim()) {
                "RATE" -> rate = p[1].trim().toIntOrNull() ?: 48000
                "PERIOD" -> period = p[1].trim().toIntOrNull() ?: 256
                "NPER" -> nper = p[1].trim().toIntOrNull() ?: 2
            }
        }
        return EngineCfg(rate, period, nper)
    }

    fun loadRoutes(): List<Pair<String, String>> =
        if (!routesFile.exists()) emptyList()
        else routesFile.readLines().mapNotNull {
            val t = it.trim().split(Regex("\\s+"))
            if (t.size >= 2 && !it.startsWith("#")) t[0] to t[1] else null
        }

    fun loadPre(): String = if (preFile.exists()) preFile.readText() else
        "# Perintah mixer (root), dijalankan tiap Start/Apply. Contoh:\n# tinymix 'NAMA KONTROL' 1\n"
    fun save(routes: List<Pair<String, String>>, pre: String, cfg: EngineCfg) {
        routesFile.writeText(routes.filter { it.first.isNotBlank() && it.second.isNotBlank() }
            .joinToString("\n") { "${it.first.trim()} ${it.second.trim()}" } + "\n")
        engineFile.writeText("RATE=${cfg.rate}\nPERIOD=${cfg.period}\nNPER=${cfg.nper}\n")
        preFile.writeText(pre)
    }

    private fun push() {
        Sh.su("mkdir -p $d && cp -f ${routesFile.path} $d/routes.conf && cp -f ${engineFile.path} $d/engine.conf && cp -f ${preFile.path} $d/pre.sh && chmod 644 $d/routes.conf $d/engine.conf $d/pre.sh")
    }

    fun start() {
        stop()
        val lib = ctx.applicationInfo.nativeLibraryDir + "/libalsad.so"
        Sh.su("mkdir -p $d && cp -f $lib $d/alsad && chmod 755 $d/alsad")
        push()
        Sh.su("cd $d && (nohup ./alsad >>alsad.log 2>&1 </dev/null &)")
    }

    fun stop() {
        Sh.su("p=\$(cat $d/alsad.pid 2>/dev/null); [ -n \"\$p\" ] && kill \$p; pkill -x alsad 2>/dev/null; sleep 1; rm -f $d/status")
    }

    fun apply() {
        if (status().running) {
            push()
            Sh.su("kill -HUP \$(cat $d/alsad.pid)")
        } else start()
    }

    fun status(): Info {
        val o = Sh.su(
            "p=\$(cat $d/alsad.pid 2>/dev/null); " +
                "if [ -n \"\$p\" ] && [ -d /proc/\$p ]; then echo RUN:1; else echo RUN:0; fi; " +
                "echo LB:\$(grep -c Loopback /proc/asound/cards); cat $d/status 2>/dev/null"
        )
        var run = false; var lb = false
        val rows = HashMap<String, String>()
        for (l in o.lines()) when {
            l.startsWith("RUN:") -> run = l.endsWith("1")
            l.startsWith("LB:") -> lb = l.drop(3).trim() != "0"
            l.contains("|") -> {
                val f = l.split("|")
                if (f.size >= 4) rows["${f[0]} ${f[1]}"] =
                    f[2] + "  xrun=" + f[3] + (if (f.size > 4 && f[4].isNotEmpty()) "  " + f[4] else "")
            }
        }
        return Info(run, lb, rows)
    }

    fun autostart(): Boolean = Sh.su("[ -f $svc ] && echo Y").contains("Y")

    fun setAutostart(on: Boolean) {
        if (on) {
            svcFile.writeText(
                "#!/system/bin/sh\n" +
                    "export PATH=\$PATH:/vendor/bin:/system/bin:/system/xbin\n" +
                    "until [ \"\$(getprop sys.boot_completed)\" = 1 ]; do sleep 2; done\n" +
                    "sleep 5\n" +
                    "cd $d && [ -x ./alsad ] && (nohup ./alsad >>alsad.log 2>&1 </dev/null &)\n"
            )
            Sh.su("mkdir -p /data/adb/service.d && cp -f ${svcFile.path} $svc && chmod 755 $svc")
        } else Sh.su("rm -f $svc")
    }
}
