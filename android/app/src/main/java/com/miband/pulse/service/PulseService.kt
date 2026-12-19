package com.miband.pulse.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.net.wifi.WifiManager
import android.os.Binder
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import androidx.core.app.NotificationCompat
import com.miband.pulse.R
import com.miband.pulse.ble.BleHeartRateManager
import com.miband.pulse.model.OverlayStyle
import com.miband.pulse.model.PulseHistoryStore
import com.miband.pulse.net.LanIpResolver
import com.miband.pulse.net.PcRelayClient
import com.miband.pulse.server.LanRelayServer
import com.miband.pulse.ui.MainActivity
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch

/**
 * Foreground service hosting the BLE GATT manager, LAN HTTP/WS/SSE relay server,
 * and lossless outbound PC relay client with WakeLock + WifiLock for zero-drop screen-off streaming.
 */
class PulseService : Service() {

    companion object {
        const val CHANNEL_ID = "miband_pulse_channel"
        const val NOTIFICATION_ID = 1001
        const val ACTION_STOP = "com.miband.pulse.ACTION_STOP"
        private const val PREFS_NAME = "miband_pulse_prefs"
        private const val KEY_OVERLAY_STYLE = "overlay_style_json"

        fun start(context: Context) {
            val intent = Intent(context, PulseService::class.java)
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                context.startForegroundService(intent)
            } else {
                context.startService(intent)
            }
        }
    }

    inner class LocalBinder : Binder() {
        val service: PulseService get() = this@PulseService
    }

    private val binder = LocalBinder()
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)

    lateinit var historyStore: PulseHistoryStore
        private set
    lateinit var bleManager: BleHeartRateManager
        private set
    lateinit var relayServer: LanRelayServer
        private set
    lateinit var pcRelayClient: PcRelayClient
        private set

    private val _overlayStyle = MutableStateFlow(OverlayStyle())
    val overlayStyle: StateFlow<OverlayStyle> = _overlayStyle.asStateFlow()

    private var cachedOverlayHtml: String = ""
    private var wakeLock: PowerManager.WakeLock? = null
    private var wifiLock: WifiManager.WifiLock? = null

    override fun onCreate() {
        super.onCreate()
        createNotificationChannel()
        cachedOverlayHtml = loadOverlayHtml()

        val prefs = applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
        prefs.getString(KEY_OVERLAY_STYLE, null)?.let { raw ->
            OverlayStyle.fromEnvelopeOrRaw(raw)?.let { _overlayStyle.value = it }
        }

        historyStore = PulseHistoryStore(PulseHistoryStore.defaultFile(applicationContext))
        bleManager = BleHeartRateManager(
            context = applicationContext,
            onPersistSample = { ts, bpm -> historyStore.append(ts, bpm) }
        )
        bleManager.seedHistory(historyStore.snapshotPoints().takeLast(60).map { it.bpm })
        relayServer = LanRelayServer(
            snapshotFlow = bleManager.snapshot,
            overlayHtmlProvider = { cachedOverlayHtml },
            snapshotEvents = bleManager.snapshotEvents,
            styleFlow = overlayStyle,
            onStyleUpdate = { style -> updateOverlayStyle(style, fromRemote = true) },
            onMockCommand = { enable, bpm -> handleMockCommand(enable, bpm) },
            historyJsonProvider = { rangeKey -> historyStore.toApiJson(rangeKey) },
            historyJsonWindowProvider = { rangeKey, endMs -> historyStore.toApiJson(rangeKey, endMs = endMs) },
            onClearHistory = { historyStore.clear() },
            onLog = { tag, msg, isErr -> bleManager.log(tag, msg, isErr) }
        )
        pcRelayClient = PcRelayClient(
            context = applicationContext,
            snapshotFlow = bleManager.snapshot,
            snapshotEvents = bleManager.snapshotEvents,
            styleFlow = overlayStyle,
            onRemoteStyle = { style -> updateOverlayStyle(style, fromRemote = true) },
            onMockCommand = { enable, bpm -> handleMockCommand(enable, bpm) },
            onLog = { tag, msg, isErr -> bleManager.log(tag, msg, isErr) }
        )

        val port = bleManager.getSavedPort()
        if (!relayServer.start(port) && port != 0) {
            bleManager.log("Server", "端口 $port 被占用，尝试自动分配空闲端口...")
            relayServer.start(0)
        }

        if (bleManager.hasBlePermissions()) {
            ensureForeground()
            bleManager.autoConnectIfReady()
        }
        pcRelayClient.autoDiscoverIfUnconfigured()

        scope.launch {
            combine(bleManager.snapshot, relayServer.viewerCount, relayServer.boundPort) { snap, viewers, boundPort ->
                Triple(snap, viewers, boundPort)
            }.collect { (snap, viewers, boundPort) ->
                if (!isForeground) return@collect
                val title = when {
                    snap.mockMode -> "模拟心率: ${snap.bpm} BPM"
                    snap.connected && !snap.stale && snap.bpm > 0 -> "实时心率: ${snap.bpm} BPM"
                    snap.connected -> "手环已连接 (等待广播数值)"
                    else -> "MiBand Pulse 运行中"
                }
                val ip = LanIpResolver.resolveWifiLanInfo(applicationContext)?.ip ?: LanIpResolver.primaryLanIp()
                val body = "http://$ip:$boundPort · OBS 连接数: $viewers"
                val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
                nm.notify(NOTIFICATION_ID, buildNotification(title, body))
            }
        }
    }

    fun updateOverlayStyle(style: OverlayStyle, fromRemote: Boolean = false) {
        if (_overlayStyle.value == style) return
        _overlayStyle.value = style
        applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
            .edit()
            .putString(KEY_OVERLAY_STYLE, style.toJson())
            .apply()
        if (fromRemote) {
            bleManager.log("Sync", "已同步远程 OBS 样式: ${style.theme}")
        }
    }

    private fun handleMockCommand(enable: Boolean?, bpm: Int?) {
        when (enable) {
            true -> bleManager.setMockMode(true, bpm)
            false -> bleManager.setMockMode(false)
            null -> if (bpm != null) bleManager.setMockMode(true, bpm)
        }
    }

    @Volatile
    private var isForeground = false

    fun ensureForeground() {
        if (isForeground) return
        val ip = LanIpResolver.resolveWifiLanInfo(applicationContext)?.ip ?: LanIpResolver.primaryLanIp()
        val port = relayServer.boundPort.value
        promoteToForeground(buildNotification("MiBand Pulse 运行中", "http://$ip:$port · OBS 就绪"))
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            isForeground = false
            releaseLocks()
            historyStore.flush()
            bleManager.disconnect()
            pcRelayClient.stop()
            relayServer.stop()
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
            return START_NOT_STICKY
        }
        ensureForeground()
        return START_STICKY
    }

    override fun onBind(intent: Intent?): IBinder = binder

    override fun onDestroy() {
        historyStore.flush()
        scope.cancel()
        releaseLocks()
        pcRelayClient.destroy()
        relayServer.stop()
        bleManager.destroy()
        super.onDestroy()
    }

    fun restartServerOnPort(newPort: Int): Boolean {
        val ok = relayServer.start(newPort)
        if (ok) {
            bleManager.savePort(newPort)
        }
        return ok
    }

    private fun promoteToForeground(notification: Notification) {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                startForeground(
                    NOTIFICATION_ID,
                    notification,
                    ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE
                )
            } else {
                startForeground(NOTIFICATION_ID, notification)
            }
            isForeground = true
            acquireLocks()
        } catch (se: SecurityException) {
            isForeground = false
            bleManager.log("Service", "等待授予蓝牙权限后启动前台保活: ${se.message}", isError = true)
        }
    }

    private fun acquireLocks() {
        runCatching {
            if (wakeLock == null) {
                val pm = getSystemService(Context.POWER_SERVICE) as PowerManager
                wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "MiBandPulse::BleRelayLock").apply {
                    setReferenceCounted(false)
                }
            }
            if (wakeLock?.isHeld == false) {
                wakeLock?.acquire(12 * 60 * 60 * 1000L)
            }
        }
        runCatching {
            if (wifiLock == null) {
                val wm = applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager
                val mode = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                    WifiManager.WIFI_MODE_FULL_LOW_LATENCY
                } else {
                    @Suppress("DEPRECATION")
                    WifiManager.WIFI_MODE_FULL_HIGH_PERF
                }
                wifiLock = wm.createWifiLock(mode, "MiBandPulse::WifiLowLatency").apply {
                    setReferenceCounted(false)
                }
            }
            if (wifiLock?.isHeld == false) {
                wifiLock?.acquire()
            }
        }
    }

    private fun releaseLocks() {
        runCatching { if (wakeLock?.isHeld == true) wakeLock?.release() }
        runCatching { if (wifiLock?.isHeld == true) wifiLock?.release() }
    }

    private fun loadOverlayHtml(): String {
        return runCatching {
            assets.open("overlay.html").bufferedReader().use { it.readText() }
        }.getOrElse {
            "<html><body style='background:transparent;color:#fff;font-family:sans-serif'>Overlay asset missing</body></html>"
        }
    }

    private fun createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val channel = NotificationChannel(
                CHANNEL_ID,
                "心率广播与 OBS 服务",
                NotificationManager.IMPORTANCE_LOW
            ).apply {
                description = "保持小米手环 BLE 连接与局域网 OBS 心率推送"
                setShowBadge(false)
            }
            val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            nm.createNotificationChannel(channel)
        }
    }

    private fun buildNotification(title: String, text: String): Notification {
        val openIntent = PendingIntent.getActivity(
            this,
            0,
            Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
        val stopIntent = PendingIntent.getService(
            this,
            1,
            Intent(this, PulseService::class.java).setAction(ACTION_STOP),
            PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
        )
        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_stat_pulse)
            .setColor(0xFFFF2E63.toInt())
            .setContentTitle(title)
            .setContentText(text)
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setContentIntent(openIntent)
            .addAction(0, "停止", stopIntent)
            .build()
    }
}
