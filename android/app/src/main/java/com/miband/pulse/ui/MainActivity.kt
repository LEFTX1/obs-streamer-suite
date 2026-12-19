package com.miband.pulse.ui

import android.Manifest
import android.content.ClipData
import android.content.ClipboardManager
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.IBinder
import android.provider.Settings
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathEffect
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.scale
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.core.content.ContextCompat
import com.miband.pulse.model.BleConnectionState
import com.miband.pulse.model.HeartRateHistoryPoint
import com.miband.pulse.model.HeartRateHistorySummary
import com.miband.pulse.model.HeartRateTier
import com.miband.pulse.model.HeartRateTimelineEvent
import com.miband.pulse.model.PcRelayStatus
import com.miband.pulse.model.PulseHistoryStore
import com.miband.pulse.model.PulseLogEntry
import com.miband.pulse.model.PulseSnapshot
import com.miband.pulse.model.PulseStats
import com.miband.pulse.model.ScannedBleDevice
import com.miband.pulse.net.LanIpResolver
import com.miband.pulse.service.PulseService
import com.miband.pulse.update.AppUpdater
import com.miband.pulse.update.UpdateManifest
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.exp
import kotlin.math.roundToInt
import kotlin.math.sin

private object PulsePalette {
    val BgDeep = Color(0xFF06080F)
    val CardTop = Color(0xFF131A28)
    val CardBottom = Color(0xFF0C101A)
    val Well = Color(0xFF070A12)
    val Crimson = Color(0xFFFF2E63)
    val CrimsonDeep = Color(0xFFBE123C)
    val Cyan = Color(0xFF38BDF8)
    val Emerald = Color(0xFF10B981)
    val Amber = Color(0xFFF59E0B)
    val TextPrimary = Color(0xFFF8FAFC)
    val TextSecondary = Color(0xFF94A3B8)
    val TextMuted = Color(0xFF64748B)
    val HairlineTop = Color.White.copy(alpha = 0.14f)
    val HairlineBottom = Color.White.copy(alpha = 0.03f)
}

private val PulseDarkColors = darkColorScheme(
    primary = PulsePalette.Crimson,
    secondary = PulsePalette.Cyan,
    background = PulsePalette.BgDeep,
    surface = PulsePalette.CardTop,
    surfaceVariant = Color(0xFF1A2234),
    onPrimary = Color.White,
    onBackground = PulsePalette.TextPrimary,
    onSurface = PulsePalette.TextPrimary
)

private data class OverlayThemePreset(
    val id: String,
    val label: String,
    val swatch: Color
)

private val OVERLAY_THEMES = listOf(
    OverlayThemePreset("neon", "极简霓虹", Color(0xFFFF2E63)),
    OverlayThemePreset("ecg", "ECG 心电", Color(0xFF28FF7E)),
    OverlayThemePreset("cyber", "赛博 HUD", Color(0xFF06D9FF)),
    OverlayThemePreset("glass", "磨砂卡片", Color(0xFFA78BFA)),
    OverlayThemePreset("ring", "运动圆环", Color(0xFFFF9500)),
    OverlayThemePreset("pixel", "像素复古", Color(0xFFF43F5E))
)

class MainActivity : ComponentActivity() {

    private var pulseService by mutableStateOf<PulseService?>(null)
    private var serviceBound = false
    private var resumeTick by mutableIntStateOf(0)

    private val connection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            val binder = service as? PulseService.LocalBinder ?: return
            val svc = binder.service
            pulseService = svc
            if (svc.bleManager.hasBlePermissions()) {
                PulseService.start(this@MainActivity)
                svc.ensureForeground()
                svc.bleManager.autoConnectIfReady()
            }
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            pulseService = null
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.dark(android.graphics.Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.dark(android.graphics.Color.TRANSPARENT)
        )
        super.onCreate(savedInstanceState)

        val bindIntent = Intent(this, PulseService::class.java)
        bindService(bindIntent, connection, Context.BIND_AUTO_CREATE)
        serviceBound = true

        setContent {
            MaterialTheme(colorScheme = PulseDarkColors) {
                Surface(
                    modifier = Modifier.fillMaxSize(),
                    color = PulsePalette.BgDeep
                ) {
                    PulseScreen(
                        service = pulseService,
                        resumeTick = resumeTick,
                        onPermissionsGranted = {
                            pulseService?.let { svc ->
                                PulseService.start(this@MainActivity)
                                svc.ensureForeground()
                                svc.bleManager.autoConnectIfReady()
                            }
                        }
                    )
                }
            }
        }
    }

    override fun onResume() {
        super.onResume()
        resumeTick++
    }

    override fun onDestroy() {
        if (serviceBound) {
            runCatching { unbindService(connection) }
            serviceBound = false
        }
        super.onDestroy()
    }
}

@Composable
private fun PulseScreen(
    service: PulseService?,
    resumeTick: Int,
    onPermissionsGranted: () -> Unit
) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var hasBlePerm by remember { mutableStateOf(checkBlePermissions(context)) }
    val requiredPerms = remember { buildRequiredPermissions() }

    val permissionLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.RequestMultiplePermissions()
    ) { _ ->
        hasBlePerm = checkBlePermissions(context)
        if (hasBlePerm) {
            onPermissionsGranted()
        }
    }

    LaunchedEffect(Unit) {
        if (!hasBlePerm) {
            permissionLauncher.launch(requiredPerms)
        }
    }

    // Cloud self-update state (matching pindou-studio)
    val appVersion = remember { AppUpdater.getCurrentVersion(context) }
    var showAboutUpdate by remember { mutableStateOf(false) }
    var showUpdateDialog by remember { mutableStateOf(false) }
    var isCheckingUpdate by remember { mutableStateOf(false) }
    var hasAvailableUpdate by remember { mutableStateOf(false) }
    var updateStatusText by remember { mutableStateOf<String?>(null) }
    var updateManifest by remember { mutableStateOf<UpdateManifest?>(null) }
    var updateProgress by remember { mutableStateOf<Float?>(null) }
    var updateError by remember { mutableStateOf<String?>(null) }
    var downloadedApk by remember { mutableStateOf<File?>(null) }

    fun triggerUpdateCheck(manual: Boolean) {
        if (isCheckingUpdate) return
        isCheckingUpdate = true
        updateError = null
        if (manual) updateStatusText = "正在连接 GitHub / 国内镜像检测新版本…"
        scope.launch {
            val res = withContext(Dispatchers.IO) { AppUpdater.fetchManifest() }
            isCheckingUpdate = false
            res.onSuccess { manifest ->
                if (manifest.versionCode > appVersion.versionCode) {
                    val merged = manifest.buildMergedSummary(appVersion.versionCode)
                    hasAvailableUpdate = true
                    updateManifest = manifest
                    downloadedApk = null
                    updateProgress = null
                    updateStatusText = if (merged.skippedCount > 1) {
                        "发现新版本 v${manifest.versionName}（含中间 ${merged.skippedCount} 个版本，一次直达）"
                    } else {
                        "发现新版本 v${manifest.versionName}"
                    }
                    if (manual || manifest.forceUpdate) {
                        showAboutUpdate = false
                        showUpdateDialog = true
                    }
                } else {
                    hasAvailableUpdate = false
                    updateStatusText = "当前已是最新版本 v${appVersion.versionName}"
                    if (manual) {
                        Toast.makeText(context, "当前已是最新版本 v${appVersion.versionName}", Toast.LENGTH_SHORT).show()
                    }
                }
            }.onFailure { err ->
                val msg = err.message ?: "请检查网络"
                if (manual) {
                    updateStatusText = "检测失败：$msg"
                    Toast.makeText(context, "检查更新失败：$msg", Toast.LENGTH_SHORT).show()
                }
            }
        }
    }

    LaunchedEffect(Unit) {
        delay(1_200L)
        triggerUpdateCheck(manual = false)
    }

    if (service == null) {
        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(PulsePalette.BgDeep),
            contentAlignment = Alignment.Center
        ) {
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                BrandLogoBadge(modifier = Modifier.size(56.dp))
                Spacer(Modifier.height(14.dp))
                Text("正在唤醒心率中继引擎...", color = PulsePalette.TextSecondary, fontSize = 13.sp)
            }
        }
        return
    }

    val snapshot by service.bleManager.snapshot.collectAsState()
    val devices by service.bleManager.scannedDevices.collectAsState()
    val stats by service.bleManager.stats.collectAsState()
    val history by service.bleManager.history.collectAsState()
    val persistedHistory by service.historyStore.points.collectAsState()
    val logs by service.bleManager.logs.collectAsState()
    val filterHrs by service.bleManager.filterByHrs.collectAsState()
    val boundAddr by service.bleManager.boundDeviceAddress.collectAsState()
    val boundName by service.bleManager.boundDeviceName.collectAsState()
    val diagnosticHint by service.bleManager.diagnosticHint.collectAsState()

    val serverRunning by service.relayServer.isRunning.collectAsState()
    val boundPort by service.relayServer.boundPort.collectAsState()
    val viewerCount by service.relayServer.viewerCount.collectAsState()
    val overlayStyle by service.overlayStyle.collectAsState()

    val pcTarget by service.pcRelayClient.target.collectAsState()
    val pcEnabled by service.pcRelayClient.enabled.collectAsState()
    val pcStatus by service.pcRelayClient.status.collectAsState()
    val pcError by service.pcRelayClient.lastError.collectAsState()
    val pcDiscovering by service.pcRelayClient.isDiscovering.collectAsState()
    val pcNetworkSummary by service.pcRelayClient.networkSummary.collectAsState()

    var manualIpRefresh by remember { mutableIntStateOf(0) }
    val lanIps = remember(serverRunning, boundPort, resumeTick, manualIpRefresh) {
        service.pcRelayClient.refreshNetworkSummary()
        val wifiIp = LanIpResolver.resolveWifiLanInfo(context)?.ip
        val resolved = LanIpResolver.getLanIpv4Addresses()
        if (!wifiIp.isNullOrBlank() && wifiIp !in resolved) listOf(wifiIp) + resolved else resolved
    }
    var selectedIp by remember { mutableStateOf<String?>(null) }
    val primaryIp = selectedIp?.takeIf { it in lanIps } ?: lanIps.firstOrNull() ?: "127.0.0.1"

    var obsCleanMode by remember { mutableStateOf(true) }
    var showLogs by remember { mutableStateOf(false) }
    var historyRangeKey by remember { mutableStateOf("all") }
    var showHistoryDialog by remember { mutableStateOf(false) }

    val activeBpm = if (!snapshot.stale && snapshot.bpm > 0) snapshot.bpm else 0
    val targetZoneColor = zoneColorFor(activeBpm)
    val animatedZoneColor by animateColorAsState(
        targetValue = targetZoneColor,
        animationSpec = tween(550),
        label = "zoneAura"
    )

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(PulsePalette.BgDeep)
    ) {
        Canvas(modifier = Modifier.fillMaxSize()) {
            drawRect(
                brush = Brush.radialGradient(
                    colors = listOf(animatedZoneColor.copy(alpha = 0.22f), Color.Transparent),
                    center = Offset(size.width * 0.22f, size.height * 0.14f),
                    radius = size.width * 0.92f
                )
            )
            drawRect(
                brush = Brush.radialGradient(
                    colors = listOf(PulsePalette.Cyan.copy(alpha = 0.12f), Color.Transparent),
                    center = Offset(size.width * 0.88f, size.height * 0.28f),
                    radius = size.width * 0.72f
                )
            )
        }

        LazyColumn(
            modifier = Modifier
                .fillMaxSize()
                .systemBarsPadding(),
            contentPadding = PaddingValues(horizontal = 16.dp, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)
        ) {
            item {
                HeaderBar(
                    snapshot = snapshot,
                    viewerCount = viewerCount,
                    versionName = appVersion.versionName,
                    hasUpdate = hasAvailableUpdate,
                    onOpenUpdate = { showAboutUpdate = true }
                )
            }

            if (!hasBlePerm) {
                item {
                    PermissionCard(
                        onRequest = { permissionLauncher.launch(requiredPerms) }
                    )
                }
            }

            item {
                HeartRateHeroCard(
                    snapshot = snapshot,
                    stats = stats,
                    history = history,
                    persistedCount = persistedHistory.size,
                    zoneColor = animatedZoneColor,
                    onOpenHistory = { showHistoryDialog = true }
                )
            }

            item {
                HistoryTimelineCard(
                    allPoints = persistedHistory,
                    rangeKey = historyRangeKey,
                    onSelectRange = { historyRangeKey = it },
                    onExpandTimeline = { showHistoryDialog = true }
                )
            }

            item {
                PcReversePushCard(
                    target = pcTarget,
                    enabled = pcEnabled,
                    status = pcStatus,
                    lastError = pcError,
                    isDiscovering = pcDiscovering,
                    networkSummary = pcNetworkSummary,
                    suggestedPrefix = primaryIp.substringBeforeLast('.', "192.168.5"),
                    onSaveAndToggle = { target, enable ->
                        service.pcRelayClient.configure(target, enable)
                    },
                    onAutoDiscover = {
                        service.pcRelayClient.discoverAndConnect(autoConnect = true)
                    }
                )
            }

            item {
                ObsStreamCard(
                    ip = primaryIp,
                    allIps = lanIps,
                    port = boundPort,
                    isRunning = serverRunning,
                    viewerCount = viewerCount,
                    mockMode = snapshot.mockMode,
                    selectedTheme = overlayStyle.theme,
                    obsCleanMode = obsCleanMode,
                    onSelectIp = { selectedIp = it },
                    onRefreshIp = { manualIpRefresh++ },
                    onSelectTheme = { themeId ->
                        service.updateOverlayStyle(overlayStyle.copy(theme = themeId))
                    },
                    onToggleObsClean = { obsCleanMode = !obsCleanMode },
                    onToggleMock = { enabled -> service.bleManager.setMockMode(enabled) },
                    onCopy = { label, text -> copyToClipboard(context, label, text) },
                    onPreviewInBrowser = { url ->
                        runCatching {
                            context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
                        }.onFailure {
                            Toast.makeText(context, "未找到可用浏览器", Toast.LENGTH_SHORT).show()
                        }
                    }
                )
            }

            item {
                BandConnectionCard(
                    snapshot = snapshot,
                    filterHrs = filterHrs,
                    boundName = boundName,
                    boundAddr = boundAddr,
                    diagnosticHint = diagnosticHint,
                    onToggleFilter = { service.bleManager.setFilterByHrs(it) },
                    onScan = {
                        if (!hasBlePerm) {
                            permissionLauncher.launch(requiredPerms)
                        } else {
                            service.bleManager.startScan()
                        }
                    },
                    onStopScan = { service.bleManager.stopScan() },
                    onReconnect = { service.bleManager.reconnectBoundDevice() },
                    onForceWake = { service.bleManager.forceWakeReconnect() },
                    onDisconnect = { service.bleManager.disconnect() },
                    onForget = { service.bleManager.forgetBoundDevice() },
                    onOpenBatterySettings = {
                        runCatching {
                            context.startActivity(Intent(Settings.ACTION_IGNORE_BATTERY_OPTIMIZATION_SETTINGS))
                        }
                    }
                )
            }

            if (devices.isNotEmpty()) {
                item {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 4.dp),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            "附近发现设备 (${devices.size})",
                            fontSize = 13.sp,
                            fontWeight = FontWeight.SemiBold,
                            color = PulsePalette.TextSecondary
                        )
                        Text(
                            "点击即可连接订阅 0x2A37",
                            fontSize = 11.sp,
                            color = PulsePalette.TextMuted
                        )
                    }
                }
                items(devices, key = { it.address }) { dev ->
                    DeviceRow(
                        device = dev,
                        isActive = snapshot.deviceAddress == dev.address &&
                            (snapshot.bleState == BleConnectionState.CONNECTED || snapshot.bleState == BleConnectionState.CONNECTING),
                        onClick = { service.bleManager.connectToDevice(dev.address, dev.name) }
                    )
                }
            }

            item {
                LogsToggleCard(
                    expanded = showLogs,
                    logs = logs,
                    onToggle = { showLogs = !showLogs }
                )
                Spacer(Modifier.height(16.dp))
            }
        }
    }

    if (showAboutUpdate) {
        AboutUpdateDialog(
            versionName = appVersion.versionName,
            versionCode = appVersion.versionCode,
            repoUrl = updateManifest?.repoUrl?.ifBlank { AppUpdater.GITHUB_REPO_URL } ?: AppUpdater.GITHUB_REPO_URL,
            isChecking = isCheckingUpdate,
            hasAvailableUpdate = hasAvailableUpdate,
            statusText = updateStatusText,
            onDismiss = { showAboutUpdate = false },
            onCopyRepo = { url -> copyToClipboard(context, "GitHub 仓库地址", url) },
            onOpenRepo = { url -> AppUpdater.openUrlInBrowser(context, url) },
            onCheckOrUpdate = {
                if (hasAvailableUpdate && updateManifest != null) {
                    showAboutUpdate = false
                    showUpdateDialog = true
                } else {
                    triggerUpdateCheck(manual = true)
                }
            }
        )
    }

    val activeManifest = updateManifest
    if (showUpdateDialog && activeManifest != null) {
        UpdateDownloadDialog(
            currentVersionCode = appVersion.versionCode,
            manifest = activeManifest,
            progress = updateProgress,
            errorText = updateError,
            downloadedApk = downloadedApk,
            onDismiss = {
                if (!activeManifest.forceUpdate) showUpdateDialog = false
            },
            onStartDownload = {
                if (updateProgress != null && downloadedApk == null) return@UpdateDownloadDialog
                updateProgress = 0f
                updateError = null
                downloadedApk = null
                scope.launch {
                    val res = withContext(Dispatchers.IO) {
                        AppUpdater.downloadAndVerifyApk(context, activeManifest) { p ->
                            updateProgress = p
                        }
                    }
                    res.onSuccess { file ->
                        updateProgress = 1f
                        downloadedApk = file
                        updateError = null
                        if (!AppUpdater.installApk(context, file)) {
                            Toast.makeText(context, "请允许安装未知应用后返回点击「立即安装」", Toast.LENGTH_LONG).show()
                        }
                    }.onFailure { err ->
                        updateProgress = null
                        updateError = err.message ?: "镜像下载失败，可使用浏览器备用下载"
                    }
                }
            },
            onInstall = {
                downloadedApk?.let { file ->
                    if (!AppUpdater.installApk(context, file)) {
                        Toast.makeText(context, "请允许安装未知应用后返回点击「立即安装」", Toast.LENGTH_LONG).show()
                    }
                }
            },
            onFallbackDownload = {
                    if (activeManifest.fallbackPageUrl.isNotBlank()) {
                    AppUpdater.openFallbackDownloadPage(context, activeManifest.fallbackPageUrl)
                }
            }
        )
    }

    if (showHistoryDialog) {
        HistoryTimelineDialog(
            allPoints = persistedHistory,
            rangeKey = historyRangeKey,
            onSelectRange = { historyRangeKey = it },
            onClearHistory = {
                service.historyStore.clear()
                Toast.makeText(context, "已清空本地持久化的心率曲线记录", Toast.LENGTH_SHORT).show()
            },
            onDismiss = { showHistoryDialog = false }
        )
    }
}

@Composable
private fun GlassCard(
    modifier: Modifier = Modifier,
    accentBorder: Color? = null,
    content: @Composable () -> Unit
) {
    val shape = RoundedCornerShape(24.dp)
    val borderBrush = if (accentBorder != null) {
        Brush.verticalGradient(
            listOf(accentBorder.copy(alpha = 0.48f), accentBorder.copy(alpha = 0.12f))
        )
    } else {
        Brush.verticalGradient(
            listOf(PulsePalette.HairlineTop, PulsePalette.HairlineBottom)
        )
    }
    Box(
        modifier = modifier
            .fillMaxWidth()
            .clip(shape)
            .background(
                Brush.verticalGradient(
                    listOf(PulsePalette.CardTop, PulsePalette.CardBottom)
                )
            )
            .border(1.dp, borderBrush, shape)
    ) {
        content()
    }
}

@Composable
private fun BrandLogoBadge(modifier: Modifier = Modifier) {
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(13.dp))
            .background(
                Brush.linearGradient(
                    listOf(Color(0xFF1B1328), Color(0xFF0A1220))
                )
            )
            .border(
                1.dp,
                Brush.linearGradient(
                    listOf(PulsePalette.Crimson.copy(alpha = 0.65f), PulsePalette.Cyan.copy(alpha = 0.55f))
                ),
                RoundedCornerShape(13.dp)
            ),
        contentAlignment = Alignment.Center
    ) {
        Canvas(modifier = Modifier.fillMaxSize().padding(6.dp)) {
            val w = size.width
            val h = size.height

            drawArc(
                color = PulsePalette.Cyan,
                startAngle = -75f,
                sweepAngle = 55f,
                useCenter = false,
                topLeft = Offset(w * 0.45f, -h * 0.05f),
                size = Size(w * 0.55f, h * 0.55f),
                style = Stroke(width = w * 0.075f, cap = StrokeCap.Round)
            )

            val heart = Path().apply {
                moveTo(w * 0.48f, h * 0.88f)
                cubicTo(w * 0.10f, h * 0.62f, w * 0.06f, h * 0.28f, w * 0.28f, h * 0.18f)
                cubicTo(w * 0.40f, h * 0.12f, w * 0.46f, h * 0.23f, w * 0.48f, h * 0.31f)
                cubicTo(w * 0.50f, h * 0.23f, w * 0.56f, h * 0.12f, w * 0.68f, h * 0.18f)
                cubicTo(w * 0.90f, h * 0.28f, w * 0.86f, h * 0.62f, w * 0.48f, h * 0.88f)
                close()
            }
            drawPath(
                path = heart,
                brush = Brush.linearGradient(
                    colors = listOf(Color(0xFFFF6B8B), PulsePalette.Crimson, PulsePalette.CrimsonDeep),
                    start = Offset(0f, 0f),
                    end = Offset(w, h)
                )
            )

            val ecg = Path().apply {
                moveTo(w * 0.14f, h * 0.52f)
                lineTo(w * 0.30f, h * 0.52f)
                lineTo(w * 0.38f, h * 0.36f)
                lineTo(w * 0.47f, h * 0.67f)
                lineTo(w * 0.57f, h * 0.31f)
                lineTo(w * 0.65f, h * 0.57f)
                lineTo(w * 0.72f, h * 0.52f)
                lineTo(w * 0.86f, h * 0.52f)
            }
            drawPath(
                path = ecg,
                color = Color.White,
                style = Stroke(width = w * 0.085f, cap = StrokeCap.Round, join = StrokeJoin.Round)
            )
        }
    }
}

@Composable
private fun HeaderBar(
    snapshot: PulseSnapshot,
    viewerCount: Int,
    versionName: String,
    hasUpdate: Boolean,
    onOpenUpdate: () -> Unit
) {
    val badgeColor = when {
        snapshot.connected && !snapshot.stale -> PulsePalette.Emerald
        snapshot.mockMode -> PulsePalette.Cyan
        snapshot.bleState == BleConnectionState.CONNECTING ||
            snapshot.bleState == BleConnectionState.RECONNECTING ||
            snapshot.bleState == BleConnectionState.SCANNING -> PulsePalette.Amber
        else -> PulsePalette.TextMuted
    }
    val infinite = rememberInfiniteTransition(label = "statusPulse")
    val pulseAlpha by infinite.animateFloat(
        initialValue = 0.45f,
        targetValue = 1f,
        animationSpec = infiniteRepeatable(
            animation = tween(900, easing = FastOutSlowInEasing),
            repeatMode = RepeatMode.Reverse
        ),
        label = "dotAlpha"
    )

    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            modifier = Modifier.weight(1f)
        ) {
            BrandLogoBadge(
                modifier = Modifier
                    .size(42.dp)
                    .clickable(onClick = onOpenUpdate)
            )
            Spacer(Modifier.width(12.dp))
            Column {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        "MiBand Pulse",
                        fontSize = 19.sp,
                        fontWeight = FontWeight.ExtraBold,
                        color = PulsePalette.TextPrimary,
                        letterSpacing = (-0.3).sp,
                        maxLines = 1
                    )
                    Spacer(Modifier.width(7.dp))
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        modifier = Modifier
                            .clip(RoundedCornerShape(8.dp))
                            .background(
                                if (hasUpdate) PulsePalette.Crimson.copy(alpha = 0.22f) else Color.White.copy(alpha = 0.08f)
                            )
                            .border(
                                1.dp,
                                if (hasUpdate) PulsePalette.Crimson.copy(alpha = 0.6f) else Color.White.copy(alpha = 0.12f),
                                RoundedCornerShape(8.dp)
                            )
                            .clickable(onClick = onOpenUpdate)
                            .padding(horizontal = 6.dp, vertical = 2.dp)
                    ) {
                        if (hasUpdate) {
                            Box(
                                modifier = Modifier
                                    .size(6.dp)
                                    .clip(CircleShape)
                                    .background(PulsePalette.Crimson)
                            )
                            Spacer(Modifier.width(4.dp))
                        }
                        Text(
                            text = if (hasUpdate) "更新" else "v$versionName",
                            fontSize = 10.sp,
                            fontWeight = FontWeight.Bold,
                            color = if (hasUpdate) Color(0xFFFDA4AF) else PulsePalette.TextSecondary,
                            maxLines = 1,
                            softWrap = false
                        )
                    }
                }
                Text(
                    "BAND 9 PRO · LAN & CLOUD",
                    fontSize = 10.sp,
                    fontWeight = FontWeight.SemiBold,
                    color = PulsePalette.TextMuted,
                    letterSpacing = 1.0.sp,
                    maxLines = 1
                )
            }
        }

        Spacer(Modifier.width(8.dp))

        Row(
            modifier = Modifier
                .clip(RoundedCornerShape(50))
                .background(badgeColor.copy(alpha = 0.14f))
                .border(1.dp, badgeColor.copy(alpha = 0.42f), RoundedCornerShape(50))
                .padding(horizontal = 11.dp, vertical = 6.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                modifier = Modifier
                    .size(8.dp)
                    .clip(CircleShape)
                    .background(
                        badgeColor.copy(
                            alpha = if (snapshot.connected || snapshot.mockMode) pulseAlpha else 0.9f
                        )
                    )
            )
            Spacer(Modifier.width(6.dp))
            Text(
                text = if (viewerCount > 0) "OBS ×$viewerCount" else stateLabel(snapshot),
                fontSize = 11.sp,
                fontWeight = FontWeight.Bold,
                color = badgeColor,
                maxLines = 1,
                softWrap = false
            )
        }
    }
}

@Composable
private fun PermissionCard(onRequest: () -> Unit) {
    GlassCard(accentBorder = PulsePalette.Crimson) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(PulsePalette.Crimson.copy(alpha = 0.10f))
                .padding(16.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(
                    "开启蓝牙与通知权限",
                    fontWeight = FontWeight.Bold,
                    color = Color(0xFFFDA4AF),
                    fontSize = 14.sp
                )
                Spacer(Modifier.height(3.dp))
                Text(
                    "用于扫描连接小米手环 9 Pro 并在锁屏后台持续向 OBS 推送心率",
                    color = PulsePalette.TextSecondary,
                    fontSize = 12.sp,
                    lineHeight = 17.sp
                )
            }
            Spacer(Modifier.width(12.dp))
            Button(
                onClick = onRequest,
                shape = RoundedCornerShape(12.dp),
                colors = ButtonDefaults.buttonColors(containerColor = PulsePalette.Crimson)
            ) {
                Text("立即授权", fontWeight = FontWeight.Bold)
            }
        }
    }
}

@Composable
private fun HeartRateHeroCard(
    snapshot: PulseSnapshot,
    stats: PulseStats,
    history: List<Int>,
    persistedCount: Int,
    zoneColor: Color,
    onOpenHistory: () -> Unit
) {
    val activeBpm = if (!snapshot.stale && snapshot.bpm > 0) snapshot.bpm else 0
    val zoneName = when {
        activeBpm == 0 -> if (snapshot.connected) "等待心率广播" else "等待设备连接"
        activeBpm < 92 -> "静息区间"
        activeBpm < 105 -> "热身升温"
        activeBpm < 125 -> "对枪激战"
        else -> "高能极限"
    }

    val targetProgress = if (activeBpm > 0) ((activeBpm - 45f) / 145f).coerceIn(0.06f, 1f) else 0f
    val animatedProgress by animateFloatAsState(
        targetValue = targetProgress,
        animationSpec = tween(durationMillis = 480, easing = FastOutSlowInEasing),
        label = "gaugeProgress"
    )

    val latestActiveBpm by rememberUpdatedState(activeBpm)
    var beatScale by remember { mutableFloatStateOf(1f) }
    var ecgSamples by remember { mutableStateOf(FloatArray(120)) }
    LaunchedEffect(Unit) {
        var phase = 0.0
        var smoothBpm = 68.0
        var lastNs = 0L
        val buffer = ecgSamples.copyOf()
        while (true) {
            withFrameNanos { frameNs ->
                if (lastNs != 0L) {
                    val dt = ((frameNs - lastNs) / 1_000_000_000.0).coerceIn(0.0, 0.08)
                    val curBpm = latestActiveBpm
                    val targetBpm = if (curBpm > 0) curBpm.toDouble() else 64.0
                    smoothBpm += (targetBpm - smoothBpm) * (dt * 4.5).coerceAtMost(1.0)
                    phase = (phase + dt * (smoothBpm / 60.0)) % 1.0
                    val lub = exp(-((phase - 0.14) * (phase - 0.14)) / 0.0032)
                    val dub = 0.52 * exp(-((phase - 0.32) * (phase - 0.32)) / 0.0044)
                    beatScale = (1.0 + 0.22 * (lub + dub)).toFloat()

                    val nextEcg = if (curBpm > 0) ecgAmplitude(phase) else 0f
                    System.arraycopy(buffer, 1, buffer, 0, buffer.size - 1)
                    buffer[buffer.size - 1] = nextEcg
                    ecgSamples = buffer.copyOf()
                }
                lastNs = frameNs
            }
        }
    }

    GlassCard(accentBorder = zoneColor) {
        Column(modifier = Modifier.padding(18.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    modifier = Modifier.size(116.dp),
                    contentAlignment = Alignment.Center
                ) {
                    Canvas(modifier = Modifier.fillMaxSize()) {
                        val strokeW = 8.dp.toPx()
                        val inset = strokeW / 2f + 4.dp.toPx()
                        val arcSize = Size(size.width - inset * 2, size.height - inset * 2)
                        val arcTopLeft = Offset(inset, inset)

                        val cx = size.width / 2f
                        val cy = size.height / 2f
                        val tickOuter = size.minDimension / 2f - 1.dp.toPx()
                        val tickInner = tickOuter - 4.dp.toPx()
                        for (i in 0..24) {
                            val deg = 150.0 + (240.0 * i / 24.0)
                            val rad = deg * PI / 180.0
                            val isMajor = i % 6 == 0
                            val p1 = Offset(
                                cx + (tickOuter * cos(rad)).toFloat(),
                                cy + (tickOuter * sin(rad)).toFloat()
                            )
                            val p2 = Offset(
                                cx + ((if (isMajor) tickInner - 2.dp.toPx() else tickInner) * cos(rad)).toFloat(),
                                cy + ((if (isMajor) tickInner - 2.dp.toPx() else tickInner) * sin(rad)).toFloat()
                            )
                            drawLine(
                                color = if (isMajor) Color.White.copy(alpha = 0.28f) else Color.White.copy(alpha = 0.10f),
                                start = p1,
                                end = p2,
                                strokeWidth = if (isMajor) 1.6.dp.toPx() else 1.dp.toPx(),
                                cap = StrokeCap.Round
                            )
                        }

                        drawArc(
                            color = Color.White.copy(alpha = 0.08f),
                            startAngle = 150f,
                            sweepAngle = 240f,
                            useCenter = false,
                            topLeft = arcTopLeft,
                            size = arcSize,
                            style = Stroke(width = strokeW, cap = StrokeCap.Round)
                        )

                        if (animatedProgress > 0.005f) {
                            drawArc(
                                color = zoneColor.copy(alpha = 0.25f),
                                startAngle = 150f,
                                sweepAngle = 240f * animatedProgress,
                                useCenter = false,
                                topLeft = arcTopLeft,
                                size = arcSize,
                                style = Stroke(width = strokeW + 6.dp.toPx(), cap = StrokeCap.Round)
                            )
                            drawArc(
                                brush = Brush.linearGradient(
                                    colors = listOf(zoneColor.copy(alpha = 0.72f), zoneColor, Color.White.copy(alpha = 0.92f)),
                                    start = Offset(0f, size.height),
                                    end = Offset(size.width, 0f)
                                ),
                                startAngle = 150f,
                                sweepAngle = 240f * animatedProgress,
                                useCenter = false,
                                topLeft = arcTopLeft,
                                size = arcSize,
                                style = Stroke(width = strokeW, cap = StrokeCap.Round)
                            )
                        }

                        val s = size.minDimension * 0.44f
                        val ox = (size.width - s) / 2f
                        val oy = (size.height - s) / 2f - 2.dp.toPx()
                        scale(beatScale, pivot = Offset(cx, cy)) {
                            val heart = Path().apply {
                                moveTo(ox + s * 0.5f, oy + s * 0.86f)
                                cubicTo(ox + s * 0.10f, oy + s * 0.60f, ox + s * 0.06f, oy + s * 0.26f, ox + s * 0.28f, oy + s * 0.16f)
                                cubicTo(ox + s * 0.40f, oy + s * 0.10f, ox + s * 0.48f, oy + s * 0.21f, ox + s * 0.50f, oy + s * 0.30f)
                                cubicTo(ox + s * 0.52f, oy + s * 0.21f, ox + s * 0.60f, oy + s * 0.10f, ox + s * 0.72f, oy + s * 0.16f)
                                cubicTo(ox + s * 0.94f, oy + s * 0.26f, ox + s * 0.90f, oy + s * 0.60f, ox + s * 0.50f, oy + s * 0.86f)
                                close()
                            }
                            drawPath(path = heart, color = zoneColor.copy(alpha = 0.90f))
                        }
                    }
                    Text(
                        text = when {
                            snapshot.mockMode -> "MOCK"
                            snapshot.connected -> "LIVE"
                            else -> "IDLE"
                        },
                        fontSize = 9.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 1.2.sp,
                        color = zoneColor.copy(alpha = 0.9f),
                        modifier = Modifier
                            .align(Alignment.BottomCenter)
                            .padding(bottom = 10.dp)
                    )
                }

                Spacer(Modifier.width(16.dp))

                Column(modifier = Modifier.weight(1f)) {
                    Row(verticalAlignment = Alignment.Bottom) {
                        Text(
                            text = if (activeBpm > 0) activeBpm.toString() else "--",
                            style = TextStyle(
                                fontSize = 62.sp,
                                fontWeight = FontWeight.Black,
                                lineHeight = 60.sp,
                                fontFeatureSettings = "tnum",
                                color = PulsePalette.TextPrimary
                            )
                        )
                        Spacer(Modifier.width(6.dp))
                        Text(
                            text = "BPM",
                            fontSize = 14.sp,
                            fontWeight = FontWeight.ExtraBold,
                            color = zoneColor,
                            letterSpacing = 0.8.sp,
                            modifier = Modifier.padding(bottom = 10.dp)
                        )
                    }

                    Spacer(Modifier.height(6.dp))

                    Row(
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        StatusChip(label = zoneName, color = zoneColor)
                        if (snapshot.sensorContact != null) {
                            StatusChip(
                                label = if (snapshot.sensorContact) "佩戴良好" else "未贴合",
                                color = if (snapshot.sensorContact) PulsePalette.Emerald else PulsePalette.Amber
                            )
                        }
                        if (activeBpm > 0 && snapshot.rrIntervalsMs.isNotEmpty()) {
                            StatusChip(
                                label = "RR ${snapshot.rrIntervalsMs.last()}ms",
                                color = PulsePalette.TextSecondary
                            )
                        }
                    }

                    val deviceHint = snapshot.deviceName?.takeIf { it.isNotBlank() }
                    if (deviceHint != null) {
                        Spacer(Modifier.height(6.dp))
                        Text(
                            text = deviceHint,
                            fontSize = 11.sp,
                            color = PulsePalette.TextMuted,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis
                        )
                    }
                }
            }

            Spacer(Modifier.height(16.dp))

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                StatWell(
                    label = "最低 MIN",
                    value = if (stats.sampleCount > 0) "${stats.minBpm}" else "--",
                    accent = PulsePalette.Cyan,
                    modifier = Modifier.weight(1f)
                )
                StatWell(
                    label = "平均 AVG",
                    value = if (stats.sampleCount > 0) "${stats.avgBpm}" else "--",
                    accent = zoneColor,
                    modifier = Modifier.weight(1f)
                )
                StatWell(
                    label = "最高 MAX",
                    value = if (stats.sampleCount > 0) "${stats.maxBpm}" else "--",
                    accent = PulsePalette.Crimson,
                    modifier = Modifier.weight(1f)
                )
            }

            Spacer(Modifier.height(12.dp))

            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(14.dp))
                    .background(PulsePalette.Well)
                    .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(14.dp))
                    .clickable(onClick = onOpenHistory)
                    .padding(horizontal = 12.dp, vertical = 10.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        "LIVE ECG & 趋势曲线",
                        fontSize = 10.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 0.8.sp,
                        color = PulsePalette.TextMuted
                    )
                    Text(
                        if (persistedCount > 0) "已持久化 $persistedCount 帧 · 查看时间线 >"
                        else if (stats.sampleCount > 0) "已采集 ${stats.sampleCount} 帧"
                        else "等待波形",
                        fontSize = 10.sp,
                        fontFamily = FontFamily.Monospace,
                        color = if (persistedCount > 0) PulsePalette.Cyan else PulsePalette.TextMuted
                    )
                }
                Spacer(Modifier.height(6.dp))
                Canvas(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(68.dp)
                ) {
                    val w = size.width
                    val h = size.height
                    val midY = h * 0.56f

                    val dashEffect = PathEffect.dashPathEffect(floatArrayOf(6f, 6f), 0f)
                    drawLine(
                        color = Color.White.copy(alpha = 0.07f),
                        start = Offset(0f, midY),
                        end = Offset(w, midY),
                        strokeWidth = 1f,
                        pathEffect = dashEffect
                    )

                    if (history.size >= 2) {
                        val minV = (history.minOrNull() ?: 60).coerceAtMost(60)
                        val maxV = (history.maxOrNull() ?: 120).coerceAtLeast(minV + 20)
                        val span = (maxV - minV).toFloat()
                        val stepX = w / (history.size - 1).coerceAtLeast(1)
                        val trendLine = Path()
                        val trendFill = Path()
                        history.forEachIndexed { idx, v ->
                            val x = idx * stepX
                            val y = h - ((v - minV) / span) * (h * 0.72f) - h * 0.08f
                            if (idx == 0) {
                                trendLine.moveTo(x, y)
                                trendFill.moveTo(x, h)
                                trendFill.lineTo(x, y)
                            } else {
                                trendLine.lineTo(x, y)
                                trendFill.lineTo(x, y)
                            }
                            if (idx == history.lastIndex) {
                                trendFill.lineTo(x, h)
                                trendFill.close()
                            }
                        }
                        drawPath(
                            path = trendFill,
                            brush = Brush.verticalGradient(
                                listOf(zoneColor.copy(alpha = 0.16f), Color.Transparent)
                            )
                        )
                        drawPath(
                            path = trendLine,
                            color = zoneColor.copy(alpha = 0.32f),
                            style = Stroke(width = 1.6.dp.toPx(), cap = StrokeCap.Round)
                        )
                    }

                    val amp = h * 0.39f
                    val ecgPath = Path()
                    val step = w / (ecgSamples.size - 1).coerceAtLeast(1)
                    for (i in ecgSamples.indices) {
                        val x = i * step
                        val y = midY - ecgSamples[i] * amp
                        if (i == 0) ecgPath.moveTo(x, y) else ecgPath.lineTo(x, y)
                    }
                    drawPath(
                        path = ecgPath,
                        brush = Brush.horizontalGradient(
                            0.0f to zoneColor.copy(alpha = 0.05f),
                            0.72f to zoneColor.copy(alpha = 0.88f),
                            1.0f to Color.White
                        ),
                        style = Stroke(width = 2.4.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round)
                    )
                    val headY = midY - ecgSamples.last() * amp
                    drawCircle(
                        color = zoneColor.copy(alpha = 0.45f),
                        radius = 6.dp.toPx(),
                        center = Offset(w - 2f, headY)
                    )
                    drawCircle(
                        color = Color.White,
                        radius = 2.8.dp.toPx(),
                        center = Offset(w - 2f, headY)
                    )
                }
            }
        }
    }
}

@Composable
private fun PcReversePushCard(
    target: String,
    enabled: Boolean,
    status: PcRelayStatus,
    lastError: String?,
    isDiscovering: Boolean,
    networkSummary: String,
    suggestedPrefix: String,
    onSaveAndToggle: (String, Boolean) -> Unit,
    onAutoDiscover: () -> Unit
) {
    var inputText by remember(target) { mutableStateOf(target) }
    val statusColor = when (status) {
        PcRelayStatus.CONNECTED_WS, PcRelayStatus.CONNECTED_HTTP -> PulsePalette.Emerald
        PcRelayStatus.CONNECTING -> PulsePalette.Amber
        PcRelayStatus.ERROR -> PulsePalette.Crimson
        PcRelayStatus.OFF -> PulsePalette.TextMuted
    }
    val statusLabel = when (status) {
        PcRelayStatus.CONNECTED_WS -> "双向直连"
        PcRelayStatus.CONNECTED_HTTP -> "HTTP推流"
        PcRelayStatus.CONNECTING -> "连接电脑中"
        PcRelayStatus.ERROR -> "连接失败"
        PcRelayStatus.OFF -> "未开启"
    }

    GlassCard(accentBorder = if (status == PcRelayStatus.CONNECTED_WS || status == PcRelayStatus.CONNECTED_HTTP) PulsePalette.Emerald else null) {
        Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(
                            "双向推流到电脑 3030",
                            fontWeight = FontWeight.Bold,
                            fontSize = 15.sp,
                            color = PulsePalette.TextPrimary,
                            maxLines = 1
                        )
                        Spacer(Modifier.width(8.dp))
                        StatusChip(label = statusLabel, color = statusColor)
                    }
                    Spacer(Modifier.height(2.dp))
                    Text(
                        "手机主动推给电脑 · $networkSummary",
                        fontSize = 11.sp,
                        color = if (networkSummary.contains("未检测到")) PulsePalette.Amber else PulsePalette.TextMuted,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                }
                Spacer(Modifier.width(8.dp))
                Switch(
                    checked = enabled,
                    onCheckedChange = { checked ->
                        onSaveAndToggle(inputText, checked)
                    },
                    colors = SwitchDefaults.colors(
                        checkedThumbColor = Color.White,
                        checkedTrackColor = PulsePalette.Emerald
                    )
                )
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    modifier = Modifier
                        .weight(1f)
                        .clip(RoundedCornerShape(12.dp))
                        .background(PulsePalette.Well)
                        .border(1.dp, Color.White.copy(alpha = 0.09f), RoundedCornerShape(12.dp))
                        .padding(horizontal = 12.dp, vertical = 11.dp)
                ) {
                    if (inputText.isEmpty()) {
                        Text(
                            "电脑局域网 IP:3030 (例 $suggestedPrefix.72:3030)",
                            fontSize = 12.sp,
                            fontFamily = FontFamily.Monospace,
                            color = PulsePalette.TextMuted,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis
                        )
                    }
                    BasicTextField(
                        value = inputText,
                        onValueChange = { inputText = it },
                        singleLine = true,
                        textStyle = TextStyle(
                            color = PulsePalette.TextPrimary,
                            fontSize = 13.sp,
                            fontFamily = FontFamily.Monospace
                        ),
                        cursorBrush = SolidColor(PulsePalette.Cyan),
                        modifier = Modifier.fillMaxWidth()
                    )
                }

                Button(
                    onClick = { onSaveAndToggle(inputText, true) },
                    shape = RoundedCornerShape(12.dp),
                    contentPadding = PaddingValues(horizontal = 14.dp, vertical = 10.dp),
                    colors = ButtonDefaults.buttonColors(containerColor = PulsePalette.Cyan)
                ) {
                    Text("直连", fontSize = 12.sp, fontWeight = FontWeight.Bold, color = Color(0xFF04121F), maxLines = 1, softWrap = false)
                }

                OutlinedButton(
                    onClick = onAutoDiscover,
                    enabled = !isDiscovering,
                    shape = RoundedCornerShape(12.dp),
                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 10.dp),
                    border = BorderStroke(1.dp, PulsePalette.Cyan.copy(alpha = 0.45f))
                ) {
                    if (isDiscovering) {
                        CircularProgressIndicator(
                            modifier = Modifier.size(14.dp),
                            strokeWidth = 2.dp,
                            color = PulsePalette.Cyan
                        )
                    } else {
                        Text("自动搜寻", fontSize = 12.sp, fontWeight = FontWeight.SemiBold, color = PulsePalette.Cyan, maxLines = 1, softWrap = false)
                    }
                }
            }

            if (!lastError.isNullOrBlank()) {
                Text(
                    "提示: $lastError",
                    fontSize = 11.sp,
                    lineHeight = 16.sp,
                    color = Color(0xFFFDA4AF),
                    maxLines = 4,
                    overflow = TextOverflow.Ellipsis
                )
            }
        }
    }
}

@Composable
private fun StatusChip(label: String, color: Color) {
    Text(
        text = label,
        fontSize = 11.sp,
        fontWeight = FontWeight.SemiBold,
        color = color,
        maxLines = 1,
        softWrap = false,
        overflow = TextOverflow.Ellipsis,
        modifier = Modifier
            .clip(RoundedCornerShape(8.dp))
            .background(color.copy(alpha = 0.14f))
            .border(1.dp, color.copy(alpha = 0.28f), RoundedCornerShape(8.dp))
            .padding(horizontal = 8.dp, vertical = 3.dp)
    )
}

@Composable
private fun StatWell(
    label: String,
    value: String,
    accent: Color,
    modifier: Modifier = Modifier
) {
    Column(
        modifier = modifier
            .clip(RoundedCornerShape(14.dp))
            .background(PulsePalette.Well)
            .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(14.dp))
            .padding(horizontal = 10.dp, vertical = 9.dp),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        Text(label, fontSize = 10.sp, fontWeight = FontWeight.SemiBold, color = PulsePalette.TextMuted)
        Spacer(Modifier.height(2.dp))
        Text(
            value,
            style = TextStyle(
                fontSize = 18.sp,
                fontWeight = FontWeight.Bold,
                fontFeatureSettings = "tnum",
                color = if (value == "--") PulsePalette.TextMuted else PulsePalette.TextPrimary
            )
        )
        Spacer(Modifier.height(3.dp))
        Box(
            modifier = Modifier
                .width(20.dp)
                .height(2.dp)
                .clip(CircleShape)
                .background(accent.copy(alpha = if (value == "--") 0.25f else 0.8f))
        )
    }
}

@Composable
private fun ObsStreamCard(
    ip: String,
    allIps: List<String>,
    port: Int,
    isRunning: Boolean,
    viewerCount: Int,
    mockMode: Boolean,
    selectedTheme: String,
    obsCleanMode: Boolean,
    onSelectIp: (String) -> Unit,
    onRefreshIp: () -> Unit,
    onSelectTheme: (String) -> Unit,
    onToggleObsClean: () -> Unit,
    onToggleMock: (Boolean) -> Unit,
    onCopy: (String, String) -> Unit,
    onPreviewInBrowser: (String) -> Unit
) {
    val obsUrl = buildString {
        append("http://").append(ip).append(':').append(port).append('/')
        val queryParts = mutableListOf<String>()
        if (obsCleanMode) queryParts += "obs=1"
        if (selectedTheme != "neon") queryParts += "theme=$selectedTheme"
        if (queryParts.isNotEmpty()) append('?').append(queryParts.joinToString("&"))
    }
    val previewUrl = if (selectedTheme == "neon") {
        "http://127.0.0.1:$port/"
    } else {
        "http://127.0.0.1:$port/?theme=$selectedTheme"
    }
    val wsUrl = "ws://$ip:$port/ws"

    GlassCard {
        Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(
                            "手机直连服务",
                            fontWeight = FontWeight.Bold,
                            fontSize = 15.sp,
                            color = PulsePalette.TextPrimary,
                            maxLines = 1
                        )
                        Spacer(Modifier.width(8.dp))
                        StatusChip(
                            label = if (isRunning) "直连 $viewerCount" else "未启动",
                            color = if (isRunning) PulsePalette.Emerald else PulsePalette.Crimson
                        )
                    }
                    Spacer(Modifier.height(2.dp))
                    Text(
                        if (isRunning) "同 Wi-Fi 下无需电脑装软件 · 端口 $port" else "正在尝试重启局域网服务...",
                        fontSize = 11.sp,
                        color = PulsePalette.TextMuted
                    )
                }

                Spacer(Modifier.width(8.dp))

                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    modifier = Modifier
                        .clip(RoundedCornerShape(14.dp))
                        .background(PulsePalette.Well)
                        .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(14.dp))
                        .padding(horizontal = 10.dp, vertical = 4.dp)
                ) {
                    Text("模拟流", fontSize = 11.sp, fontWeight = FontWeight.SemiBold, color = PulsePalette.TextSecondary, maxLines = 1, softWrap = false)
                    Spacer(Modifier.width(6.dp))
                    Switch(
                        checked = mockMode,
                        onCheckedChange = onToggleMock,
                        colors = SwitchDefaults.colors(
                            checkedThumbColor = Color.White,
                            checkedTrackColor = PulsePalette.Cyan
                        )
                    )
                }
            }

            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        "OBS 叠加皮肤预设 (实时同步电脑端)",
                        fontSize = 11.sp,
                        fontWeight = FontWeight.SemiBold,
                        color = PulsePalette.TextSecondary
                    )
                    Text(
                        text = if (obsCleanMode) "✓ 纯净模式 (?obs=1)" else "显示调试浮标",
                        fontSize = 11.sp,
                        fontWeight = FontWeight.SemiBold,
                        color = if (obsCleanMode) PulsePalette.Emerald else PulsePalette.TextMuted,
                        maxLines = 1,
                        softWrap = false,
                        modifier = Modifier
                            .clip(RoundedCornerShape(8.dp))
                            .background(Color.White.copy(alpha = 0.05f))
                            .clickable(onClick = onToggleObsClean)
                            .padding(horizontal = 8.dp, vertical = 3.dp)
                    )
                }

                OVERLAY_THEMES.chunked(3).forEach { rowPresets ->
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        rowPresets.forEach { preset ->
                            val selected = selectedTheme == preset.id
                            Row(
                                modifier = Modifier
                                    .weight(1f)
                                    .clip(RoundedCornerShape(12.dp))
                                    .background(
                                        if (selected) preset.swatch.copy(alpha = 0.16f) else PulsePalette.Well
                                    )
                                    .border(
                                        1.dp,
                                        if (selected) preset.swatch.copy(alpha = 0.72f) else Color.White.copy(alpha = 0.07f),
                                        RoundedCornerShape(12.dp)
                                    )
                                    .clickable { onSelectTheme(preset.id) }
                                    .padding(horizontal = 8.dp, vertical = 8.dp),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.Center
                            ) {
                                Box(
                                    modifier = Modifier
                                        .size(7.dp)
                                        .clip(CircleShape)
                                        .background(preset.swatch)
                                )
                                Spacer(Modifier.width(6.dp))
                                Text(
                                    preset.label,
                                    fontSize = 11.sp,
                                    fontWeight = if (selected) FontWeight.Bold else FontWeight.Medium,
                                    color = if (selected) PulsePalette.TextPrimary else PulsePalette.TextSecondary,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                            }
                        }
                    }
                }
            }

            CopyAddressBox(
                badge = "OBS URL",
                badgeColor = PulsePalette.Crimson,
                label = "OBS「浏览器源」直接填写此地址",
                value = obsUrl,
                onClick = { onCopy("OBS 浏览器源地址", obsUrl) }
            )

            CopyAddressBox(
                badge = "WS API",
                badgeColor = PulsePalette.Cyan,
                label = "WebSocket 实时数据流",
                value = wsUrl,
                onClick = { onCopy("WebSocket 地址", wsUrl) }
            )

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                OutlinedButton(
                    onClick = { onPreviewInBrowser(previewUrl) },
                    shape = RoundedCornerShape(12.dp),
                    modifier = Modifier.weight(1f),
                    contentPadding = PaddingValues(vertical = 8.dp)
                ) {
                    Text("手机浏览器预览样式", fontSize = 12.sp, color = PulsePalette.TextPrimary, maxLines = 1)
                }
                OutlinedButton(
                    onClick = onRefreshIp,
                    shape = RoundedCornerShape(12.dp),
                    contentPadding = PaddingValues(horizontal = 14.dp, vertical = 8.dp)
                ) {
                    Text("刷新 IP", fontSize = 12.sp, color = PulsePalette.Cyan, maxLines = 1, softWrap = false)
                }
            }

            if (allIps.size > 1) {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("切换网卡:", fontSize = 11.sp, color = PulsePalette.TextMuted)
                    allIps.forEach { candidate ->
                        val active = candidate == ip
                        Text(
                            text = candidate,
                            fontSize = 11.sp,
                            fontFamily = FontFamily.Monospace,
                            color = if (active) PulsePalette.Cyan else PulsePalette.TextSecondary,
                            modifier = Modifier
                                .clip(RoundedCornerShape(8.dp))
                                .background(
                                    if (active) PulsePalette.Cyan.copy(alpha = 0.16f) else PulsePalette.Well
                                )
                                .border(
                                    1.dp,
                                    if (active) PulsePalette.Cyan.copy(alpha = 0.55f) else Color.White.copy(alpha = 0.08f),
                                    RoundedCornerShape(8.dp)
                                )
                                .clickable { onSelectIp(candidate) }
                                .padding(horizontal = 8.dp, vertical = 4.dp)
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun CopyAddressBox(
    badge: String,
    badgeColor: Color,
    label: String,
    value: String,
    onClick: () -> Unit
) {
    var justCopied by remember { mutableStateOf(false) }
    LaunchedEffect(justCopied) {
        if (justCopied) {
            delay(1_400L)
            justCopied = false
        }
    }

    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(PulsePalette.Well)
            .border(
                1.dp,
                if (justCopied) PulsePalette.Emerald.copy(alpha = 0.65f) else Color.White.copy(alpha = 0.07f),
                RoundedCornerShape(14.dp)
            )
            .clickable {
                justCopied = true
                onClick()
            }
            .padding(horizontal = 12.dp, vertical = 10.dp)
    ) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                modifier = Modifier.weight(1f)
            ) {
                Text(
                    badge,
                    fontSize = 9.sp,
                    fontWeight = FontWeight.ExtraBold,
                    color = badgeColor,
                    maxLines = 1,
                    softWrap = false,
                    modifier = Modifier
                        .clip(RoundedCornerShape(5.dp))
                        .background(badgeColor.copy(alpha = 0.16f))
                        .padding(horizontal = 5.dp, vertical = 2.dp)
                )
                Spacer(Modifier.width(6.dp))
                Text(
                    label,
                    fontSize = 11.sp,
                    color = PulsePalette.TextSecondary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis
                )
            }
            Spacer(Modifier.width(8.dp))
            Text(
                if (justCopied) "已复制 ✓" else "复制",
                fontSize = 11.sp,
                fontWeight = FontWeight.Bold,
                color = if (justCopied) PulsePalette.Emerald else badgeColor,
                maxLines = 1,
                softWrap = false
            )
        }
        Spacer(Modifier.height(5.dp))
        Text(
            value,
            fontFamily = FontFamily.Monospace,
            fontSize = 13.sp,
            fontWeight = FontWeight.Medium,
            color = PulsePalette.TextPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis
        )
    }
}

@Composable
private fun BandConnectionCard(
    snapshot: PulseSnapshot,
    filterHrs: Boolean,
    boundName: String?,
    boundAddr: String?,
    diagnosticHint: String?,
    onToggleFilter: (Boolean) -> Unit,
    onScan: () -> Unit,
    onStopScan: () -> Unit,
    onReconnect: () -> Unit,
    onForceWake: () -> Unit,
    onDisconnect: () -> Unit,
    onForget: () -> Unit,
    onOpenBatterySettings: () -> Unit
) {
    val isScanning = snapshot.bleState == BleConnectionState.SCANNING
    val isConnectedOrConnecting = snapshot.bleState == BleConnectionState.CONNECTED ||
        snapshot.bleState == BleConnectionState.CONNECTING ||
        snapshot.bleState == BleConnectionState.RECONNECTING

    GlassCard {
        Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    "小米手环 9 Pro 连接",
                    fontWeight = FontWeight.Bold,
                    fontSize = 15.sp,
                    color = PulsePalette.TextPrimary
                )
                Text(
                    "后台防杀设置 ›",
                    fontSize = 11.sp,
                    fontWeight = FontWeight.SemiBold,
                    color = PulsePalette.Cyan,
                    modifier = Modifier
                        .clip(RoundedCornerShape(8.dp))
                        .background(PulsePalette.Cyan.copy(alpha = 0.12f))
                        .clickable(onClick = onOpenBatterySettings)
                        .padding(horizontal = 9.dp, vertical = 4.dp)
                )
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                StepBadge("1", "手环开「心率广播」", Modifier.weight(1f))
                StepBadge("2", "提前或连后再开皆可", Modifier.weight(1f))
                StepBadge("3", "点击扫描选定手环", Modifier.weight(1f))
            }

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(14.dp))
                    .background(PulsePalette.Well)
                    .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(14.dp))
                    .padding(horizontal = 12.dp, vertical = 8.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text("仅显示 0x180D 心率广播设备", fontSize = 13.sp, fontWeight = FontWeight.Medium, color = PulsePalette.TextPrimary)
                    Text("支持扫描并兼容已配对/系统已连手环", fontSize = 11.sp, color = PulsePalette.TextMuted)
                }
                Switch(
                    checked = filterHrs,
                    onCheckedChange = onToggleFilter,
                    colors = SwitchDefaults.colors(
                        checkedThumbColor = Color.White,
                        checkedTrackColor = PulsePalette.Crimson
                    )
                )
            }

            if (!diagnosticHint.isNullOrBlank()) {
                Text(
                    text = "💡 $diagnosticHint",
                    fontSize = 11.5.sp,
                    lineHeight = 16.sp,
                    color = Color(0xFFFDE68A),
                    maxLines = 3,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(12.dp))
                        .background(PulsePalette.Amber.copy(alpha = 0.12f))
                        .border(1.dp, PulsePalette.Amber.copy(alpha = 0.42f), RoundedCornerShape(12.dp))
                        .padding(horizontal = 11.dp, vertical = 9.dp)
                )
            }

            Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                val btnColors = ButtonDefaults.buttonColors(
                    containerColor = if (isScanning) PulsePalette.Amber else PulsePalette.Crimson,
                    contentColor = Color.White
                )
                Button(
                    onClick = if (isScanning) onStopScan else onScan,
                    modifier = Modifier
                        .weight(1f)
                        .height(46.dp),
                    shape = RoundedCornerShape(14.dp),
                    colors = btnColors
                ) {
                    Text(
                        if (isScanning) "停止扫描" else "扫描手环",
                        fontWeight = FontWeight.Bold,
                        fontSize = 14.sp
                    )
                }

                if (isConnectedOrConnecting) {
                    OutlinedButton(
                        onClick = onDisconnect,
                        modifier = Modifier
                            .weight(1f)
                            .height(46.dp),
                        shape = RoundedCornerShape(14.dp)
                    ) {
                        Text("断开连接", fontWeight = FontWeight.SemiBold)
                    }
                } else if (!boundAddr.isNullOrBlank()) {
                    OutlinedButton(
                        onClick = onReconnect,
                        modifier = Modifier
                            .weight(1f)
                            .height(46.dp),
                        shape = RoundedCornerShape(14.dp)
                    ) {
                        Text("重连记忆手环", fontWeight = FontWeight.SemiBold, color = PulsePalette.Cyan, maxLines = 1, softWrap = false)
                    }
                }
            }

            if (isConnectedOrConnecting || !boundAddr.isNullOrBlank()) {
                OutlinedButton(
                    onClick = onForceWake,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(42.dp),
                    shape = RoundedCornerShape(12.dp),
                    border = BorderStroke(1.dp, PulsePalette.Cyan.copy(alpha = 0.48f))
                ) {
                    Text(
                        "⚡ 强制唤醒心率广播（软重订 → 断链重扫）",
                        fontSize = 12.5.sp,
                        fontWeight = FontWeight.SemiBold,
                        color = PulsePalette.Cyan,
                        maxLines = 1,
                        softWrap = false,
                        overflow = TextOverflow.Ellipsis
                    )
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    text = if (!boundAddr.isNullOrBlank()) {
                        "已记住: ${boundName ?: boundAddr} ($boundAddr)"
                    } else {
                        "暂无绑定手环记录（首次连接后自动记忆，支持随机 MAC 轮转）"
                    },
                    fontSize = 11.sp,
                    color = PulsePalette.TextMuted,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f)
                )
                if (!boundAddr.isNullOrBlank()) {
                    Spacer(Modifier.width(8.dp))
                    Text(
                        "忘记",
                        fontSize = 11.sp,
                        fontWeight = FontWeight.SemiBold,
                        color = Color(0xFFF87171),
                        modifier = Modifier.clickable(onClick = onForget)
                    )
                }
            }
        }
    }
}

@Composable
private fun StepBadge(num: String, title: String, modifier: Modifier = Modifier) {
    Column(
        modifier = modifier
            .clip(RoundedCornerShape(12.dp))
            .background(PulsePalette.Well)
            .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(12.dp))
            .padding(horizontal = 8.dp, vertical = 8.dp),
        horizontalAlignment = Alignment.Start
    ) {
        Text(
            "STEP $num",
            fontSize = 9.sp,
            fontWeight = FontWeight.ExtraBold,
            color = PulsePalette.Crimson,
            letterSpacing = 0.6.sp
        )
        Spacer(Modifier.height(2.dp))
        Text(
            title,
            fontSize = 11.sp,
            color = PulsePalette.TextSecondary,
            lineHeight = 14.sp,
            maxLines = 2
        )
    }
}

@Composable
private fun DeviceRow(
    device: ScannedBleDevice,
    isActive: Boolean,
    onClick: () -> Unit
) {
    val borderColor = when {
        isActive -> PulsePalette.Cyan
        device.hasHeartRateService -> PulsePalette.Emerald.copy(alpha = 0.45f)
        else -> Color.White.copy(alpha = 0.08f)
    }
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(16.dp))
            .background(if (isActive) Color(0xFF15243A) else PulsePalette.CardTop)
            .border(1.dp, borderColor, RoundedCornerShape(16.dp))
            .clickable(onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween
    ) {
        Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.weight(1f)) {
            RssiBars(rssi = device.rssi)
            Spacer(Modifier.width(12.dp))
            Column(modifier = Modifier.weight(1f)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(
                        device.name,
                        fontWeight = FontWeight.Bold,
                        fontSize = 14.sp,
                        color = PulsePalette.TextPrimary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                    if (device.hasHeartRateService) {
                        Spacer(Modifier.width(6.dp))
                        StatusChip("0x180D", PulsePalette.Emerald)
                    } else if (device.isXiaomiLike) {
                        Spacer(Modifier.width(6.dp))
                        StatusChip("Xiaomi", PulsePalette.Cyan)
                    }
                }
                Spacer(Modifier.height(2.dp))
                Text(
                    "${device.address} · ${device.rssi} dBm",
                    fontSize = 11.sp,
                    fontFamily = FontFamily.Monospace,
                    color = PulsePalette.TextMuted
                )
            }
        }
        Spacer(Modifier.width(8.dp))
        Text(
            if (isActive) "已连接" else "连接",
            fontSize = 12.sp,
            fontWeight = FontWeight.Bold,
            color = if (isActive) PulsePalette.Emerald else PulsePalette.Cyan,
            maxLines = 1,
            softWrap = false,
            modifier = Modifier
                .clip(RoundedCornerShape(10.dp))
                .background((if (isActive) PulsePalette.Emerald else PulsePalette.Cyan).copy(alpha = 0.14f))
                .padding(horizontal = 10.dp, vertical = 6.dp)
        )
    }
}

@Composable
private fun RssiBars(rssi: Int) {
    val activeBars = when {
        rssi >= -60 -> 4
        rssi >= -72 -> 3
        rssi >= -84 -> 2
        else -> 1
    }
    val barColor = when (activeBars) {
        4, 3 -> PulsePalette.Emerald
        2 -> PulsePalette.Amber
        else -> PulsePalette.Crimson
    }
    Canvas(modifier = Modifier.size(width = 18.dp, height = 16.dp)) {
        val barW = size.width / 6.5f
        val gap = barW * 0.7f
        for (i in 0 until 4) {
            val h = size.height * (0.28f + 0.24f * i)
            val x = i * (barW + gap)
            val y = size.height - h
            drawRoundRect(
                color = if (i < activeBars) barColor else Color.White.copy(alpha = 0.14f),
                topLeft = Offset(x, y),
                size = Size(barW, h),
                cornerRadius = CornerRadius(2f, 2f)
            )
        }
    }
}

@Composable
private fun LogsToggleCard(
    expanded: Boolean,
    logs: List<PulseLogEntry>,
    onToggle: () -> Unit
) {
    val fmt = remember { SimpleDateFormat("HH:mm:ss", Locale.getDefault()) }
    GlassCard {
        Column(modifier = Modifier.padding(14.dp)) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clickable(onClick = onToggle),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    "运行诊断日志 (${logs.size})",
                    fontSize = 13.sp,
                    fontWeight = FontWeight.SemiBold,
                    color = PulsePalette.TextSecondary
                )
                Text(
                    if (expanded) "收起 ▲" else "展开 ▼",
                    fontSize = 11.sp,
                    fontWeight = FontWeight.SemiBold,
                    color = PulsePalette.Cyan
                )
            }
            if (expanded) {
                Spacer(Modifier.height(10.dp))
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(12.dp))
                        .background(PulsePalette.Well)
                        .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(12.dp))
                        .padding(10.dp),
                    verticalArrangement = Arrangement.spacedBy(4.dp)
                ) {
                    if (logs.isEmpty()) {
                        Text("暂无日志", fontSize = 11.sp, color = PulsePalette.TextMuted)
                    } else {
                        logs.asReversed().take(25).forEach { entry ->
                            val t = fmt.format(Date(entry.timestampMs))
                            Text(
                                "[$t][${entry.tag}] ${entry.message}",
                                fontSize = 11.sp,
                                fontFamily = FontFamily.Monospace,
                                color = if (entry.isError) Color(0xFFF87171) else PulsePalette.TextSecondary
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun AboutUpdateDialog(
    versionName: String,
    versionCode: Long,
    repoUrl: String,
    isChecking: Boolean,
    hasAvailableUpdate: Boolean,
    statusText: String?,
    onDismiss: () -> Unit,
    onCopyRepo: (String) -> Unit,
    onOpenRepo: (String) -> Unit,
    onCheckOrUpdate: () -> Unit
) {
    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = PulsePalette.CardTop,
        title = {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                BrandLogoBadge(modifier = Modifier.size(34.dp))
                Column {
                    Text("MiBand Pulse v$versionName", fontWeight = FontWeight.Bold, fontSize = 16.sp, color = PulsePalette.TextPrimary)
                    Text("本地无线中继 · 云端多镜像自更新 (Build $versionCode)", fontSize = 11.sp, color = PulsePalette.TextMuted)
                }
            }
        },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(12.dp))
                        .background(PulsePalette.Well)
                        .border(1.dp, Color.White.copy(alpha = 0.08f), RoundedCornerShape(12.dp))
                        .padding(10.dp),
                    verticalArrangement = Arrangement.spacedBy(6.dp)
                ) {
                    Text("GitHub 云端推送仓库", fontWeight = FontWeight.Bold, fontSize = 12.sp, color = PulsePalette.TextPrimary)
                    Text(
                        repoUrl,
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                        color = PulsePalette.Cyan,
                        modifier = Modifier.clickable { onOpenRepo(repoUrl) }
                    )
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        OutlinedButton(
                            onClick = { onCopyRepo(repoUrl) },
                            modifier = Modifier.weight(1f),
                            contentPadding = PaddingValues(vertical = 6.dp)
                        ) { Text("复制地址", fontSize = 12.sp) }
                        OutlinedButton(
                            onClick = { onOpenRepo(repoUrl) },
                            modifier = Modifier.weight(1f),
                            border = BorderStroke(1.dp, PulsePalette.Cyan),
                            contentPadding = PaddingValues(vertical = 6.dp)
                        ) { Text("打开 GitHub", fontSize = 12.sp, color = PulsePalette.Cyan) }
                    }
                }

                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(12.dp))
                        .background(PulsePalette.Well)
                        .border(
                            1.dp,
                            if (hasAvailableUpdate) PulsePalette.Crimson.copy(alpha = 0.6f) else Color.White.copy(alpha = 0.08f),
                            RoundedCornerShape(12.dp)
                        )
                        .padding(10.dp),
                    verticalArrangement = Arrangement.spacedBy(6.dp)
                ) {
                    Text("云端版本检测（国内加速 · 跨版本合并直达）", fontWeight = FontWeight.Bold, fontSize = 12.sp, color = PulsePalette.TextPrimary)
                    Text(
                        "与豆绘工坊同源的多镜像清单检测（ghfast / gh-proxy / jsDelivr），SHA-256 校验后直装升级并保留手环与电脑配置。",
                        fontSize = 11.5.sp,
                        color = PulsePalette.TextSecondary
                    )
                    if (!statusText.isNullOrBlank()) {
                        Text(
                            statusText,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.SemiBold,
                            color = if (hasAvailableUpdate) PulsePalette.Crimson else PulsePalette.Emerald
                        )
                    }
                }
            }
        },
        dismissButton = {
            TextButton(onClick = onDismiss) { Text("关闭", color = PulsePalette.TextMuted) }
        },
        confirmButton = {
            Button(
                onClick = onCheckOrUpdate,
                enabled = !isChecking,
                colors = ButtonDefaults.buttonColors(containerColor = PulsePalette.Crimson)
            ) {
                if (isChecking) {
                    CircularProgressIndicator(modifier = Modifier.size(14.dp), strokeWidth = 2.dp, color = Color.White)
                    Spacer(Modifier.width(6.dp))
                    Text("正在检测…")
                } else {
                    Text(if (hasAvailableUpdate) "立即更新到最新版" else "检查更新", fontWeight = FontWeight.Bold)
                }
            }
        }
    )
}

@Composable
private fun UpdateDownloadDialog(
    currentVersionCode: Long,
    manifest: UpdateManifest,
    progress: Float?,
    errorText: String?,
    downloadedApk: File?,
    onDismiss: () -> Unit,
    onStartDownload: () -> Unit,
    onInstall: () -> Unit,
    onFallbackDownload: () -> Unit
) {
    val mergedSummary = remember(manifest, currentVersionCode) {
        manifest.buildMergedSummary(currentVersionCode)
    }
    AlertDialog(
        onDismissRequest = onDismiss,
        containerColor = PulsePalette.CardTop,
        title = { Text("发现新版本 v${manifest.versionName}", fontWeight = FontWeight.Bold, color = PulsePalette.TextPrimary) },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                if (mergedSummary.skippedCount > 1) {
                    Surface(
                        color = PulsePalette.Crimson.copy(alpha = 0.16f),
                        shape = RoundedCornerShape(8.dp),
                        border = BorderStroke(1.dp, PulsePalette.Crimson.copy(alpha = 0.45f))
                    ) {
                        Text(
                            "已合并跳过期间的 ${mergedSummary.skippedCount} 个版本更新，一次直达 v${manifest.versionName}",
                            fontSize = 11.5.sp,
                            fontWeight = FontWeight.SemiBold,
                            color = Color(0xFFFDA4AF),
                            modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp)
                        )
                    }
                }
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .heightIn(max = 220.dp)
                        .verticalScroll(rememberScrollState())
                ) {
                    Text(mergedSummary.mergedChangelog, fontSize = 13.sp, color = PulsePalette.TextSecondary)
                }
                if (progress != null) {
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        LinearProgressIndicator(
                            progress = { progress.coerceIn(0f, 1f) },
                            modifier = Modifier.fillMaxWidth(),
                            color = PulsePalette.Crimson
                        )
                        Text(
                            if (downloadedApk != null) "SHA-256 校验通过，准备安装"
                            else "正在从国内高速节点下载… ${(progress * 100).roundToInt()}%",
                            fontSize = 11.5.sp,
                            color = PulsePalette.TextMuted
                        )
                    }
                }
                if (!errorText.isNullOrBlank()) {
                    Text(errorText, fontSize = 12.sp, color = Color(0xFFFDA4AF))
                }
            }
        },
        dismissButton = {
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                if (manifest.fallbackPageUrl.isNotBlank()) {
                    TextButton(onClick = onFallbackDownload) { Text("浏览器下载", color = PulsePalette.Cyan) }
                }
                if (!manifest.forceUpdate) {
                    TextButton(onClick = onDismiss) { Text("稍后", color = PulsePalette.TextMuted) }
                }
            }
        },
        confirmButton = {
            when {
                downloadedApk != null -> {
                    Button(onClick = onInstall, colors = ButtonDefaults.buttonColors(containerColor = PulsePalette.Emerald)) {
                        Text("立即安装", fontWeight = FontWeight.Bold)
                    }
                }
                progress != null -> {
                    Button(onClick = {}, enabled = false) { Text("下载中…") }
                }
                else -> {
                    Button(onClick = onStartDownload, colors = ButtonDefaults.buttonColors(containerColor = PulsePalette.Crimson)) {
                        Text("立即更新", fontWeight = FontWeight.Bold)
                    }
                }
            }
        }
    )
}

private fun ecgAmplitude(phase: Double): Float {
    return when {
        phase > 0.08 && phase < 0.16 -> (0.18 * sin(((phase - 0.08) / 0.08) * PI)).toFloat()
        phase >= 0.20 && phase < 0.23 -> (-0.22 * ((phase - 0.20) / 0.03)).toFloat()
        phase >= 0.23 && phase < 0.26 -> (-0.22 + 1.18 * ((phase - 0.23) / 0.03)).toFloat()
        phase >= 0.26 && phase < 0.295 -> (0.96 - 1.30 * ((phase - 0.26) / 0.035)).toFloat()
        phase >= 0.295 && phase < 0.33 -> (-0.34 * (1.0 - (phase - 0.295) / 0.035)).toFloat()
        phase >= 0.42 && phase < 0.56 -> (0.26 * sin(((phase - 0.42) / 0.14) * PI)).toFloat()
        else -> 0f
    }
}

private fun zoneColorFor(activeBpm: Int): Color = when {
    activeBpm <= 0 -> PulsePalette.Crimson
    activeBpm < 92 -> PulsePalette.Cyan
    activeBpm < 105 -> PulsePalette.Emerald
    activeBpm < 125 -> PulsePalette.Amber
    else -> PulsePalette.Crimson
}

private fun stateLabel(snapshot: PulseSnapshot): String = when {
    snapshot.mockMode -> "模拟推流"
    snapshot.bleState == BleConnectionState.CONNECTED -> "手环在线"
    snapshot.bleState == BleConnectionState.CONNECTING -> "连接中"
    snapshot.bleState == BleConnectionState.RECONNECTING -> "重连中"
    snapshot.bleState == BleConnectionState.SCANNING -> "扫描中"
    snapshot.bleState == BleConnectionState.BLUETOOTH_OFF -> "蓝牙未开"
    else -> "待机"
}

private fun buildRequiredPermissions(): Array<String> {
    val perms = mutableListOf<String>()
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        perms += Manifest.permission.BLUETOOTH_SCAN
        perms += Manifest.permission.BLUETOOTH_CONNECT
    } else {
        perms += Manifest.permission.ACCESS_FINE_LOCATION
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
        perms += Manifest.permission.POST_NOTIFICATIONS
    }
    return perms.toTypedArray()
}

private fun checkBlePermissions(context: Context): Boolean {
    return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
        ContextCompat.checkSelfPermission(context, Manifest.permission.BLUETOOTH_SCAN) == PackageManager.PERMISSION_GRANTED &&
            ContextCompat.checkSelfPermission(context, Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED
    } else {
        ContextCompat.checkSelfPermission(context, Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED
    }
}

private fun copyToClipboard(context: Context, label: String, text: String) {
    val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
    cm.setPrimaryClip(ClipData.newPlainText(label, text))
    Toast.makeText(context, "已复制$label", Toast.LENGTH_SHORT).show()
}

private val HISTORY_RANGES = listOf(
    "10m" to "10分钟",
    "30m" to "30分钟",
    "1h" to "1小时",
    "6h" to "6小时",
    "all" to "全部"
)

private fun tierColor(tier: HeartRateTier): Color = when (tier) {
    HeartRateTier.LOW -> PulsePalette.Cyan
    HeartRateTier.MID -> Color(0xFFE879F9)
    HeartRateTier.HIGH -> PulsePalette.Crimson
}

private fun tierBadgeLabel(tier: HeartRateTier): String = when (tier) {
    HeartRateTier.LOW -> "冷静"
    HeartRateTier.MID -> "对枪"
    HeartRateTier.HIGH -> "爆表"
}

private fun formatClockHms(ts: Long): String {
    if (ts <= 0L) return "--:--:--"
    return SimpleDateFormat("HH:mm:ss", Locale.getDefault()).format(Date(ts))
}

private fun formatDurationCompact(startTs: Long, endTs: Long): String {
    if (startTs <= 0L || endTs <= startTs) return "0秒"
    val sec = ((endTs - startTs) / 1000L).coerceAtLeast(1L)
    val h = sec / 3600L
    val m = (sec % 3600L) / 60L
    val s = sec % 60L
    return when {
        h > 0 -> "${h}时${m}分"
        m > 0 -> "${m}分${s}秒"
        else -> "${s}秒"
    }
}

@Composable
private fun HistoryTimelineCard(
    allPoints: List<HeartRateHistoryPoint>,
    rangeKey: String,
    onSelectRange: (String) -> Unit,
    onExpandTimeline: () -> Unit
) {
    val filtered = remember(allPoints, rangeKey) {
        PulseHistoryStore.filterByRange(allPoints, rangeKey)
    }
    val summary = remember(filtered) { PulseHistoryStore.summarize(filtered) }
    val curvePoints = remember(filtered) { PulseHistoryStore.downsampleMinMax(filtered, maxOutputPoints = 220) }
    val recentEvents = remember(filtered) { PulseHistoryStore.extractTimelineEvents(filtered, maxEvents = 6) }
    var inspectedTs by remember(rangeKey) { mutableStateOf<Long?>(null) }
    val windowMs = PulseHistoryStore.parseRangeMs(rangeKey)
    val nowMs = System.currentTimeMillis()
    val xWindowEnd = if (windowMs != null) nowMs else null
    val xWindowStart = if (windowMs != null) (nowMs - windowMs) else null
    val inspectedIdx = remember(curvePoints, inspectedTs) {
        val target = inspectedTs ?: return@remember null
        curvePoints.indices.minByOrNull { kotlin.math.abs(curvePoints[it].ts - target) }
    }

    GlassCard {
        Column(modifier = Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Text(
                            "持续心率曲线 & 时间线",
                            fontWeight = FontWeight.Bold,
                            fontSize = 15.sp,
                            color = PulsePalette.TextPrimary
                        )
                        Spacer(Modifier.width(8.dp))
                        StatusChip(
                            label = if (allPoints.isNotEmpty()) "${allPoints.size} 帧" else "本地保存",
                            color = PulsePalette.Cyan
                        )
                    }
                    Text(
                        if (summary.count > 0)
                            "持久化保留 ${formatDurationCompact(summary.firstTs, summary.lastTs)} · 点击或滑动曲线看详情"
                        else
                            "连接手环后将自动本地持久化记录每一帧心率",
                        fontSize = 11.sp,
                        color = PulsePalette.TextMuted
                    )
                }
                OutlinedButton(
                    onClick = onExpandTimeline,
                    shape = RoundedCornerShape(12.dp),
                    contentPadding = PaddingValues(horizontal = 10.dp, vertical = 6.dp),
                    border = BorderStroke(1.dp, PulsePalette.Cyan.copy(alpha = 0.45f))
                ) {
                    Text("时间线详情", fontSize = 11.sp, fontWeight = FontWeight.SemiBold, color = PulsePalette.Cyan, maxLines = 1)
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                HISTORY_RANGES.forEach { (key, label) ->
                    val active = rangeKey == key
                    Row(
                        modifier = Modifier
                            .weight(1f)
                            .clip(RoundedCornerShape(10.dp))
                            .background(if (active) PulsePalette.Cyan.copy(alpha = 0.18f) else PulsePalette.Well)
                            .border(
                                1.dp,
                                if (active) PulsePalette.Cyan.copy(alpha = 0.7f) else Color.White.copy(alpha = 0.08f),
                                RoundedCornerShape(10.dp)
                            )
                            .clickable { onSelectRange(key) }
                            .padding(vertical = 6.dp, horizontal = 2.dp),
                        horizontalArrangement = Arrangement.Center,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            label,
                            fontSize = 10.5.sp,
                            fontWeight = if (active) FontWeight.Bold else FontWeight.Medium,
                            color = if (active) PulsePalette.Cyan else PulsePalette.TextSecondary,
                            maxLines = 1,
                            softWrap = false
                        )
                    }
                }
            }

            if (summary.count > 0) {
                val activePoint = inspectedIdx?.let { curvePoints.getOrNull(it) }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    if (activePoint != null) {
                        val t = HeartRateTier.fromBpm(activePoint.bpm)
                        Text(
                            "指针: ${formatClockHms(activePoint.ts)} · ${activePoint.bpm} BPM (${tierBadgeLabel(t)})",
                            fontSize = 11.sp,
                            fontFamily = FontFamily.Monospace,
                            fontWeight = FontWeight.Bold,
                            color = tierColor(t)
                        )
                    } else {
                        Text(
                            "低 ${summary.minBpm} (${formatClockHms(summary.minTs).take(5)})  ·  均 ${summary.avgBpm}  ·  峰 ${summary.maxBpm} (${formatClockHms(summary.maxTs).take(5)})",
                            fontSize = 11.sp,
                            fontFamily = FontFamily.Monospace,
                            color = PulsePalette.TextSecondary
                        )
                    }
                }

                HistoryCurveCanvas(
                    points = curvePoints,
                    selectedIndex = inspectedIdx,
                    windowStartMs = xWindowStart,
                    windowEndMs = xWindowEnd,
                    onSelectIndex = { idx ->
                        inspectedTs = idx?.let { curvePoints.getOrNull(it)?.ts }
                    },
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(116.dp)
                )

                TierRatioBar(summary = summary)

                if (recentEvents.isNotEmpty()) {
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .clip(RoundedCornerShape(14.dp))
                            .background(PulsePalette.Well)
                            .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(14.dp))
                            .padding(horizontal = 12.dp, vertical = 10.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        recentEvents.forEachIndexed { idx, ev ->
                            val isSelected = inspectedTs != null && kotlin.math.abs((inspectedTs ?: 0L) - ev.ts) <= 1_000L
                            TimelineEventRow(
                                event = ev,
                                showConnector = idx != recentEvents.lastIndex,
                                isSelected = isSelected,
                                onClick = {
                                    inspectedTs = if (isSelected) null else ev.ts
                                }
                            )
                        }
                    }
                }
            } else {
                Box(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(74.dp)
                        .clip(RoundedCornerShape(14.dp))
                        .background(PulsePalette.Well)
                        .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(14.dp)),
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        "该时段暂无本地心率数据",
                        fontSize = 12.sp,
                        color = PulsePalette.TextMuted
                    )
                }
            }
        }
    }
}

@Composable
private fun HistoryCurveCanvas(
    points: List<HeartRateHistoryPoint>,
    selectedIndex: Int?,
    windowStartMs: Long? = null,
    windowEndMs: Long? = null,
    onSelectIndex: (Int?) -> Unit,
    modifier: Modifier = Modifier
) {
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(14.dp))
            .background(PulsePalette.Well)
            .border(1.dp, Color.White.copy(alpha = 0.07f), RoundedCornerShape(14.dp))
            .padding(horizontal = 10.dp, vertical = 8.dp)
    ) {
        if (points.size < 2) {
            Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                Text(
                    points.firstOrNull()?.let { "${formatClockHms(it.ts)} · ${it.bpm} BPM" } ?: "采集至少 2 帧后绘制曲线",
                    fontSize = 11.sp,
                    color = PulsePalette.TextMuted
                )
            }
        } else {
            val minRaw = points.minOf { it.bpm }
            val maxRaw = points.maxOf { it.bpm }
            val minBpm = minOf(minRaw - 6, 55).coerceAtLeast(35)
            val maxBpm = maxOf(maxRaw + 8, 145).coerceAtMost(220)
            val span = (maxBpm - minBpm).coerceAtLeast(20).toFloat()
            val xStartTs = if (windowStartMs != null && windowEndMs != null && windowEndMs > windowStartMs) windowStartMs else points.first().ts
            val xEndTs = if (windowStartMs != null && windowEndMs != null && windowEndMs > windowStartMs) windowEndMs else points.last().ts
            val tsSpan = (xEndTs - xStartTs).coerceAtLeast(1L).toFloat()

            fun nearestByTapFrac(frac: Float): Int {
                if (xEndTs > xStartTs) {
                    val targetTs = xStartTs + (frac * tsSpan).toLong()
                    return points.indices.minByOrNull { kotlin.math.abs(points[it].ts - targetTs) } ?: 0
                }
                return (frac * (points.size - 1)).roundToInt().coerceIn(0, points.lastIndex)
            }

            Column(modifier = Modifier.fillMaxSize()) {
                Canvas(
                    modifier = Modifier
                        .fillMaxWidth()
                        .weight(1f)
                        .pointerInput(points, xStartTs, xEndTs) {
                            detectTapGestures { pos ->
                                val frac = (pos.x / size.width.coerceAtLeast(1)).coerceIn(0f, 1f)
                                onSelectIndex(nearestByTapFrac(frac))
                            }
                        }
                        .pointerInput(points, xStartTs, xEndTs) {
                            detectHorizontalDragGestures { change, _ ->
                                change.consume()
                                val frac = (change.position.x / size.width.coerceAtLeast(1)).coerceIn(0f, 1f)
                                onSelectIndex(nearestByTapFrac(frac))
                            }
                        }
                ) {
                    val w = size.width
                    val h = size.height
                    fun yFor(bpm: Int): Float = h - ((bpm - minBpm) / span) * (h * 0.86f) - h * 0.07f
                    val dash = PathEffect.dashPathEffect(floatArrayOf(6f, 6f), 0f)

                    if (92 in minBpm..maxBpm) {
                        val y92 = yFor(92)
                        drawLine(
                            color = PulsePalette.Cyan.copy(alpha = 0.25f),
                            start = Offset(0f, y92),
                            end = Offset(w, y92),
                            strokeWidth = 1.dp.toPx(),
                            pathEffect = dash
                        )
                    }
                    if (105 in minBpm..maxBpm) {
                        val y105 = yFor(105)
                        drawLine(
                            color = PulsePalette.Crimson.copy(alpha = 0.30f),
                            start = Offset(0f, y105),
                            end = Offset(w, y105),
                            strokeWidth = 1.dp.toPx(),
                            pathEffect = dash
                        )
                    }

                    fun xFor(idx: Int): Float = if (xEndTs > xStartTs) {
                        (((points[idx].ts - xStartTs) / tsSpan).coerceIn(0f, 1f)) * w
                    } else {
                        (idx.toFloat() / (points.size - 1)) * w
                    }

                    // Split segments across >20s disconnect gaps so gaps do not create diagonal bridges
                    val gapThresholdMs = 20_000L
                    var runStart = 0
                    val areaBrush = Brush.verticalGradient(
                        listOf(Color(0xFFE879F9).copy(alpha = 0.24f), PulsePalette.Cyan.copy(alpha = 0.03f))
                    )
                    for (i in 1..points.size) {
                        val isBreak = (i == points.size) || (points[i].ts - points[i - 1].ts > gapThresholdMs)
                        if (isBreak) {
                            val runEnd = i - 1
                            if (runEnd > runStart) {
                                val areaPath = Path()
                                areaPath.moveTo(xFor(runStart), h)
                                for (k in runStart..runEnd) {
                                    areaPath.lineTo(xFor(k), yFor(points[k].bpm))
                                }
                                areaPath.lineTo(xFor(runEnd), h)
                                areaPath.close()
                                drawPath(path = areaPath, brush = areaBrush)

                                for (k in (runStart + 1)..runEnd) {
                                    val p0 = points[k - 1]
                                    val p1 = points[k]
                                    val segColor = tierColor(HeartRateTier.fromBpm(maxOf(p0.bpm, p1.bpm)))
                                    drawLine(
                                        color = segColor,
                                        start = Offset(xFor(k - 1), yFor(p0.bpm)),
                                        end = Offset(xFor(k), yFor(p1.bpm)),
                                        strokeWidth = 2.dp.toPx(),
                                        cap = StrokeCap.Round
                                    )
                                }
                            }
                            runStart = i
                        }
                    }

                    val sel = selectedIndex?.coerceIn(0, points.lastIndex)
                    if (sel != null) {
                        val sx = xFor(sel)
                        val sy = yFor(points[sel].bpm)
                        val selColor = tierColor(HeartRateTier.fromBpm(points[sel].bpm))
                        drawLine(
                            color = Color.White.copy(alpha = 0.5f),
                            start = Offset(sx, 0f),
                            end = Offset(sx, h),
                            strokeWidth = 1.dp.toPx()
                        )
                        drawCircle(color = selColor.copy(alpha = 0.35f), radius = 8.dp.toPx(), center = Offset(sx, sy))
                        drawCircle(color = Color.White, radius = 3.5.dp.toPx(), center = Offset(sx, sy))
                    }
                }

                Spacer(Modifier.height(4.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Text(formatClockHms(xStartTs), fontSize = 9.sp, fontFamily = FontFamily.Monospace, color = PulsePalette.TextMuted)
                    Text("虚线 92 / 105", fontSize = 9.sp, color = PulsePalette.TextMuted)
                    Text(formatClockHms(xEndTs), fontSize = 9.sp, fontFamily = FontFamily.Monospace, color = PulsePalette.TextMuted)
                }
            }
        }
    }
}

@Composable
private fun TierRatioBar(summary: HeartRateHistorySummary) {
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .height(7.dp)
                .clip(RoundedCornerShape(999.dp))
                .background(PulsePalette.Well)
        ) {
            if (summary.lowPct > 0) {
                Box(Modifier.weight(summary.lowPct.toFloat()).fillMaxSize().background(PulsePalette.Cyan))
            }
            if (summary.midPct > 0) {
                Box(Modifier.weight(summary.midPct.toFloat()).fillMaxSize().background(Color(0xFFE879F9)))
            }
            if (summary.highPct > 0) {
                Box(Modifier.weight(summary.highPct.toFloat()).fillMaxSize().background(PulsePalette.Crimson))
            }
        }
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Text("冷静 <92: ${summary.lowPct}%", fontSize = 10.sp, color = PulsePalette.Cyan)
            Text("对枪 92+: ${summary.midPct}%", fontSize = 10.sp, color = Color(0xFFE879F9))
            Text("爆表 105+: ${summary.highPct}%", fontSize = 10.sp, color = PulsePalette.Crimson)
        }
    }
}

@Composable
private fun TimelineEventRow(
    event: HeartRateTimelineEvent,
    showConnector: Boolean,
    isSelected: Boolean = false,
    onClick: () -> Unit
) {
    val color = tierColor(event.tier)
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(10.dp))
            .background(if (isSelected) color.copy(alpha = 0.14f) else Color.Transparent)
            .border(
                1.dp,
                if (isSelected) color.copy(alpha = 0.48f) else Color.Transparent,
                RoundedCornerShape(10.dp)
            )
            .clickable(onClick = onClick)
            .padding(horizontal = 4.dp, vertical = 2.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Column(
            horizontalAlignment = Alignment.CenterHorizontally,
            modifier = Modifier.width(18.dp)
        ) {
            Box(
                modifier = Modifier
                    .size(8.dp)
                    .clip(CircleShape)
                    .background(color)
            )
            if (showConnector) {
                Box(
                    modifier = Modifier
                        .width(1.5.dp)
                        .height(14.dp)
                        .background(Color.White.copy(alpha = 0.14f))
                )
            }
        }
        Spacer(Modifier.width(8.dp))
        Text(
            text = formatClockHms(event.ts),
            fontSize = 11.sp,
            fontFamily = FontFamily.Monospace,
            color = PulsePalette.TextMuted
        )
        Spacer(Modifier.width(10.dp))
        Text(
            text = event.title,
            fontSize = 12.sp,
            fontWeight = FontWeight.Medium,
            color = PulsePalette.TextPrimary,
            modifier = Modifier.weight(1f),
            maxLines = 1,
            overflow = TextOverflow.Ellipsis
        )
        StatusChip(label = "${event.bpm} BPM", color = color)
    }
}

@Composable
private fun HistoryTimelineDialog(
    allPoints: List<HeartRateHistoryPoint>,
    rangeKey: String,
    onSelectRange: (String) -> Unit,
    onClearHistory: () -> Unit,
    onDismiss: () -> Unit
) {
    val filtered = remember(allPoints, rangeKey) { PulseHistoryStore.filterByRange(allPoints, rangeKey) }
    val summary = remember(filtered) { PulseHistoryStore.summarize(filtered) }
    val curvePoints = remember(filtered) { PulseHistoryStore.downsampleMinMax(filtered, maxOutputPoints = 360) }
    val events = remember(filtered) { PulseHistoryStore.extractTimelineEvents(filtered, maxEvents = 60) }
    var inspectedTs by remember(rangeKey) { mutableStateOf<Long?>(null) }
    val windowMs = PulseHistoryStore.parseRangeMs(rangeKey)
    val nowMs = System.currentTimeMillis()
    val xWindowEnd = if (windowMs != null) nowMs else null
    val xWindowStart = if (windowMs != null) (nowMs - windowMs) else null
    val inspectedIdx = remember(curvePoints, inspectedTs) {
        val target = inspectedTs ?: return@remember null
        curvePoints.indices.minByOrNull { kotlin.math.abs(curvePoints[it].ts - target) }
    }
    var confirmClear by remember { mutableStateOf(false) }

    Dialog(
        onDismissRequest = onDismiss,
        properties = DialogProperties(usePlatformDefaultWidth = false)
    ) {
        Surface(
            modifier = Modifier
                .fillMaxSize()
                .padding(12.dp),
            shape = RoundedCornerShape(24.dp),
            color = PulsePalette.CardTop,
            border = BorderStroke(1.dp, Color.White.copy(alpha = 0.14f))
        ) {
            Column(
                modifier = Modifier
                    .fillMaxSize()
                    .padding(16.dp),
                verticalArrangement = Arrangement.spacedBy(12.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Column {
                        Text("心率曲线 & 完整时间线", fontSize = 17.sp, fontWeight = FontWeight.ExtraBold, color = PulsePalette.TextPrimary)
                        Text(
                            "共持久化 ${summary.count} 帧 · 时长 ${formatDurationCompact(summary.firstTs, summary.lastTs)}",
                            fontSize = 11.sp,
                            color = PulsePalette.TextMuted
                        )
                    }
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        if (allPoints.isNotEmpty()) {
                            TextButton(onClick = { confirmClear = true }) {
                                Text("清空", color = PulsePalette.Crimson, fontSize = 12.sp)
                            }
                        }
                        TextButton(onClick = onDismiss) {
                            Text("关闭", color = PulsePalette.Cyan, fontSize = 13.sp, fontWeight = FontWeight.Bold)
                        }
                    }
                }

                Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                    HISTORY_RANGES.forEach { (key, label) ->
                        val active = rangeKey == key
                        Row(
                            modifier = Modifier
                                .weight(1f)
                                .clip(RoundedCornerShape(10.dp))
                                .background(if (active) PulsePalette.Cyan.copy(alpha = 0.2f) else PulsePalette.Well)
                                .border(1.dp, if (active) PulsePalette.Cyan else Color.White.copy(alpha = 0.08f), RoundedCornerShape(10.dp))
                                .clickable { onSelectRange(key) }
                                .padding(vertical = 7.dp, horizontal = 2.dp),
                            horizontalArrangement = Arrangement.Center,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(label, fontSize = 10.5.sp, fontWeight = FontWeight.Bold, color = if (active) PulsePalette.Cyan else PulsePalette.TextSecondary, maxLines = 1, softWrap = false)
                        }
                    }
                }

                if (summary.count > 0) {
                    Row(modifier = Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        StatWell(
                            label = "最低 ${formatClockHms(summary.minTs).take(5)}",
                            value = "${summary.minBpm}",
                            accent = PulsePalette.Cyan,
                            modifier = Modifier.weight(1f)
                        )
                        StatWell(
                            label = "平均 AVG",
                            value = "${summary.avgBpm}",
                            accent = Color(0xFFE879F9),
                            modifier = Modifier.weight(1f)
                        )
                        StatWell(
                            label = "峰值 ${formatClockHms(summary.maxTs).take(5)}",
                            value = "${summary.maxBpm}",
                            accent = PulsePalette.Crimson,
                            modifier = Modifier.weight(1f)
                        )
                    }

                    val activePt = inspectedIdx?.let { curvePoints.getOrNull(it) }
                    Text(
                        text = if (activePt != null) {
                            val tier = HeartRateTier.fromBpm(activePt.bpm)
                            "当前选中: ${formatClockHms(activePt.ts)} · ${activePt.bpm} BPM (${tierBadgeLabel(tier)})"
                        } else {
                            "左右滑动或点击下方曲线查看任意时刻心率，点击时间线事件可自动定位"
                        },
                        fontSize = 11.sp,
                        fontFamily = FontFamily.Monospace,
                        color = activePt?.let { tierColor(HeartRateTier.fromBpm(it.bpm)) } ?: PulsePalette.TextMuted
                    )

                    HistoryCurveCanvas(
                        points = curvePoints,
                        selectedIndex = inspectedIdx,
                        windowStartMs = xWindowStart,
                        windowEndMs = xWindowEnd,
                        onSelectIndex = { idx ->
                            inspectedTs = idx?.let { curvePoints.getOrNull(it)?.ts }
                        },
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(160.dp)
                    )

                    TierRatioBar(summary = summary)

                    Text("时间线事件记录 (${events.size})", fontSize = 12.sp, fontWeight = FontWeight.Bold, color = PulsePalette.TextSecondary)

                    LazyColumn(
                        modifier = Modifier
                            .fillMaxWidth()
                            .weight(1f)
                            .clip(RoundedCornerShape(14.dp))
                            .background(PulsePalette.Well)
                            .border(1.dp, Color.White.copy(alpha = 0.06f), RoundedCornerShape(14.dp))
                            .padding(12.dp),
                        verticalArrangement = Arrangement.spacedBy(10.dp)
                    ) {
                        items(events.size) { idx ->
                            val ev = events[idx]
                            val isSelected = inspectedTs != null && kotlin.math.abs((inspectedTs ?: 0L) - ev.ts) <= 1_000L
                            TimelineEventRow(
                                event = ev,
                                showConnector = idx != events.lastIndex,
                                isSelected = isSelected,
                                onClick = {
                                    inspectedTs = if (isSelected) null else ev.ts
                                }
                            )
                        }
                    }
                } else {
                    Box(Modifier.fillMaxWidth().weight(1f), contentAlignment = Alignment.Center) {
                        Text("暂无本地持久化心率记录，连上手环后将自动保存", color = PulsePalette.TextMuted, fontSize = 13.sp)
                    }
                }
            }
        }
    }

    if (confirmClear) {
        AlertDialog(
            onDismissRequest = { confirmClear = false },
            containerColor = PulsePalette.CardTop,
            title = { Text("清空本地历史记录？", fontWeight = FontWeight.Bold, color = PulsePalette.TextPrimary) },
            text = { Text("将清除手机本地持久化的所有历史心率曲线与时间线节点，不影响当前直播推流。", color = PulsePalette.TextSecondary, fontSize = 13.sp) },
            confirmButton = {
                Button(
                    onClick = {
                        confirmClear = false
                        onClearHistory()
                    },
                    colors = ButtonDefaults.buttonColors(containerColor = PulsePalette.Crimson)
                ) {
                    Text("确认清空", fontWeight = FontWeight.Bold)
                }
            },
            dismissButton = {
                TextButton(onClick = { confirmClear = false }) {
                    Text("取消", color = PulsePalette.TextSecondary)
                }
            }
        )
    }
}
