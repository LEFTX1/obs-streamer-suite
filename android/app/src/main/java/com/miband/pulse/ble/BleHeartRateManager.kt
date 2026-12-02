package com.miband.pulse.ble

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Build
import android.os.ParcelUuid
import androidx.core.content.ContextCompat
import com.miband.pulse.model.BleConnectionState
import com.miband.pulse.model.PulseLogEntry
import com.miband.pulse.model.PulseSnapshot
import com.miband.pulse.model.PulseStats
import com.miband.pulse.model.ScannedBleDevice
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.roundToInt
import kotlin.math.sin

/**
 * Native Android BLE Heart Rate Monitor (GATT 0x180D / 0x2A37) tailored for Xiaomi Smart Band 9 Pro+.
 *
 * Key reliability behaviors incorporated from GitHub ecosystem findings:
 * - Always connects with TRANSPORT_LE so dual-mode bands don't fail on BR/EDR handshake.
 * - Persists both device address AND advertised name to survive RPA random MAC rotation.
 * - Separates "stale data" (>12s silence) from ACL disconnect so unworn bands show `--` without thrashing GATT.
 * - Uses monotonic connectEpoch guard to prevent stale disconnect callbacks from clobbering new connections.
 */
@SuppressLint("MissingPermission")
class BleHeartRateManager(
    private val context: Context,
    private val onPersistSample: ((Long, Int) -> Unit)? = null
) {

    companion object {
        private const val PREFS_NAME = "miband_pulse_prefs"
        private const val KEY_BOUND_ADDR = "bound_address"
        private const val KEY_BOUND_NAME = "bound_name"
        private const val KEY_FILTER_HRS = "filter_hrs"
        private const val KEY_SERVER_PORT = "server_port"

        private const val SCAN_TIMEOUT_MS = 12_000L
        private const val STALE_TIMEOUT_MS = 12_000L
        private const val MAX_LOG_ENTRIES = 80
        private const val MAX_HISTORY_POINTS = 60
    }

    private val prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    private val bluetoothManager: BluetoothManager? =
        context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager
    private val bluetoothAdapter: BluetoothAdapter?
        get() = bluetoothManager?.adapter

    private val _snapshot = MutableStateFlow(
        PulseSnapshot(bleState = if (isBluetoothEnabled()) BleConnectionState.IDLE else BleConnectionState.BLUETOOTH_OFF)
    )
    val snapshot: StateFlow<PulseSnapshot> = _snapshot.asStateFlow()

    // Lossless buffered stream so rapid BLE packets are never conflated by StateFlow
    private val _snapshotEvents = MutableSharedFlow<PulseSnapshot>(
        replay = 1,
        extraBufferCapacity = 256,
        onBufferOverflow = BufferOverflow.DROP_OLDEST
    )
    val snapshotEvents: SharedFlow<PulseSnapshot> = _snapshotEvents.asSharedFlow()

    private val _scannedDevices = MutableStateFlow<List<ScannedBleDevice>>(emptyList())
    val scannedDevices: StateFlow<List<ScannedBleDevice>> = _scannedDevices.asStateFlow()

    private val _stats = MutableStateFlow(PulseStats())
    val stats: StateFlow<PulseStats> = _stats.asStateFlow()

    private val _history = MutableStateFlow<List<Int>>(emptyList())
    val history: StateFlow<List<Int>> = _history.asStateFlow()

    private val _logs = MutableStateFlow<List<PulseLogEntry>>(emptyList())
    val logs: StateFlow<List<PulseLogEntry>> = _logs.asStateFlow()

    private val _filterByHrs = MutableStateFlow(prefs.getBoolean(KEY_FILTER_HRS, true))
    val filterByHrs: StateFlow<Boolean> = _filterByHrs.asStateFlow()

    private val _boundDeviceName = MutableStateFlow(prefs.getString(KEY_BOUND_NAME, null))
    val boundDeviceName: StateFlow<String?> = _boundDeviceName.asStateFlow()

    private val _boundDeviceAddress = MutableStateFlow(prefs.getString(KEY_BOUND_ADDR, null))
    val boundDeviceAddress: StateFlow<String?> = _boundDeviceAddress.asStateFlow()

    private val seqGen = AtomicLong(0L)
    private val connectEpoch = AtomicLong(0L)
    private val scanResultsMap = ConcurrentHashMap<String, ScannedBleDevice>()

    @Volatile private var activeGatt: BluetoothGatt? = null
    @Volatile private var activeScanCallback: ScanCallback? = null
    @Volatile private var activeScanner: BluetoothLeScanner? = null
    @Volatile private var manualDisconnect = false
    @Volatile private var lastPacketMs = 0L
    @Volatile private var mockFixedBpm: Int? = null

    private var scanTimeoutJob: Job? = null
    private var reconnectJob: Job? = null
    private var serviceRetryJob: Job? = null
    private var wakeCheckJob: Job? = null
    private var watchdogJob: Job? = null
    private var mockJob: Job? = null
    private var sessionSumBpm: Long = 0L
    @Volatile private var hasReceivedSampleInEpoch = false
    @Volatile private var autoConnectStarted = false

    private var receiverRegistered = false
    private val btStateReceiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context?, intent: Intent?) {
            if (intent?.action != BluetoothAdapter.ACTION_STATE_CHANGED) return
            val state = intent.getIntExtra(BluetoothAdapter.EXTRA_STATE, BluetoothAdapter.ERROR)
            if (state == BluetoothAdapter.STATE_TURNING_OFF || state == BluetoothAdapter.STATE_OFF) {
                log("BLE", "系统蓝牙已关闭", isError = true)
                manualDisconnect = true
                stopBleInternal(BleConnectionState.BLUETOOTH_OFF)
            } else if (state == BluetoothAdapter.STATE_ON) {
                log("BLE", "系统蓝牙已开启")
                if (_snapshot.value.bleState == BleConnectionState.BLUETOOTH_OFF) {
                    updateSnapshot { it.copy(bleState = BleConnectionState.IDLE) }
                }
            }
        }
    }

    init {
        registerBtReceiver()
        startWatchdog()
    }

    fun getSavedPort(): Int = prefs.getInt(KEY_SERVER_PORT, 3030)

    fun savePort(port: Int) {
        prefs.edit().putInt(KEY_SERVER_PORT, port).apply()
    }

    fun setFilterByHrs(enabled: Boolean) {
        _filterByHrs.value = enabled
        prefs.edit().putBoolean(KEY_FILTER_HRS, enabled).apply()
    }

    fun forgetBoundDevice() {
        prefs.edit().remove(KEY_BOUND_ADDR).remove(KEY_BOUND_NAME).apply()
        _boundDeviceAddress.value = null
        _boundDeviceName.value = null
        log("BLE", "已清除绑定手环记忆")
    }

    fun hasBlePermissions(): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            hasPerm(android.Manifest.permission.BLUETOOTH_SCAN) &&
                hasPerm(android.Manifest.permission.BLUETOOTH_CONNECT)
        } else {
            hasPerm(android.Manifest.permission.ACCESS_FINE_LOCATION)
        }
    }

    private fun hasPerm(perm: String): Boolean =
        ContextCompat.checkSelfPermission(context, perm) == PackageManager.PERMISSION_GRANTED

    fun isBluetoothEnabled(): Boolean = bluetoothAdapter?.isEnabled == true

    /**
     * Automatically scans and attaches when permissions are granted so pre-enabled
     * Heart Rate Broadcasts on the band are picked up without manual re-toggling.
     */
    fun autoConnectIfReady() {
        if (autoConnectStarted) return
        if (!hasBlePermissions() || !isBluetoothEnabled()) return
        val cur = _snapshot.value
        if (cur.connected || cur.mockMode || cur.bleState == BleConnectionState.CONNECTING) return
        val targetAddr = _boundDeviceAddress.value
        val targetName = _boundDeviceName.value
        if (targetAddr.isNullOrBlank() && targetName.isNullOrBlank()) return
        autoConnectStarted = true
        scope.launch {
            log("BLE", "检测到记忆设备 ${targetName ?: targetAddr}，自动扫描捕获心率广播...")
            val found = scanOnceForMatchingDevice(targetAddr.orEmpty(), targetName.orEmpty())
            val connectAddr = found ?: targetAddr
            if (!connectAddr.isNullOrBlank() && !manualDisconnect && isBluetoothEnabled()) {
                connectToDevice(connectAddr, targetName)
            }
        }
    }

    fun startScan() {
        if (!hasBlePermissions()) {
            log("BLE", "缺少蓝牙权限，无法扫描", isError = true)
            return
        }
        val adapter = bluetoothAdapter
        if (adapter == null || !adapter.isEnabled) {
            updateSnapshot { it.copy(bleState = BleConnectionState.BLUETOOTH_OFF) }
            log("BLE", "请先打开手机蓝牙", isError = true)
            return
        }
        val scanner = adapter.bluetoothLeScanner
        if (scanner == null) {
            log("BLE", "无法获取 BLE Scanner", isError = true)
            return
        }

        stopScan()
        scanResultsMap.clear()
        _scannedDevices.value = emptyList()
        seedConnectedAndBondedDevices(adapter)

        val filterEnabled = _filterByHrs.value
        val filters = if (filterEnabled) {
            listOf(
                ScanFilter.Builder()
                    .setServiceUuid(ParcelUuid(BleHeartRateUuids.HEART_RATE_SERVICE))
                    .build()
            )
        } else {
            emptyList()
        }
        val settings = ScanSettings.Builder()
            .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
            .build()

        val callback = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult) {
                handleScanResult(result)
            }

            override fun onBatchScanResults(results: MutableList<ScanResult>) {
                results.forEach { handleScanResult(it) }
            }

            override fun onScanFailed(errorCode: Int) {
                log("BLE", "扫描失败 errorCode=$errorCode", isError = true)
                if (_snapshot.value.bleState == BleConnectionState.SCANNING) {
                    updateSnapshot { it.copy(bleState = BleConnectionState.IDLE) }
                }
            }
        }

        activeScanner = scanner
        activeScanCallback = callback
        if (_snapshot.value.bleState != BleConnectionState.CONNECTED) {
            updateSnapshot { it.copy(bleState = BleConnectionState.SCANNING) }
        }
        log("BLE", if (filterEnabled) "开始扫描心率广播设备 (0x180D)..." else "开始全量扫描 BLE 设备...")
        scanner.startScan(filters, settings, callback)

        scanTimeoutJob?.cancel()
        scanTimeoutJob = scope.launch {
            delay(SCAN_TIMEOUT_MS)
            stopScan()
        }
    }

    fun stopScan() {
        scanTimeoutJob?.cancel()
        scanTimeoutJob = null
        val cb = activeScanCallback
        val sc = activeScanner
        activeScanCallback = null
        activeScanner = null
        if (cb != null && sc != null && hasBlePermissions() && isBluetoothEnabled()) {
            runCatching { sc.stopScan(cb) }
        }
        if (_snapshot.value.bleState == BleConnectionState.SCANNING) {
            updateSnapshot { it.copy(bleState = BleConnectionState.IDLE) }
        }
    }

    private fun handleScanResult(result: ScanResult) {
        val device = result.device ?: return
        val addr = device.address ?: return
        val record = result.scanRecord
        val advertisedName = record?.deviceName ?: runCatching { device.name }.getOrNull()
        val existing = scanResultsMap[addr]
        val finalName = advertisedName?.takeIf { it.isNotBlank() }
            ?: existing?.name?.takeIf { it != "未命名设备" }
            ?: "未命名设备"
        val hasHrs = record?.serviceUuids?.any { it.uuid == BleHeartRateUuids.HEART_RATE_SERVICE } == true ||
            (existing?.hasHeartRateService == true)

        val entry = ScannedBleDevice(
            address = addr,
            name = finalName,
            rssi = result.rssi,
            hasHeartRateService = hasHrs,
            lastSeenMs = System.currentTimeMillis()
        )
        upsertScannedDevice(entry)
    }

    private fun seedConnectedAndBondedDevices(adapter: BluetoothAdapter) {
        val boundAddr = _boundDeviceAddress.value
        val boundName = _boundDeviceName.value
        val connectedGatt = runCatching { bluetoothManager?.getConnectedDevices(BluetoothProfile.GATT) }.getOrNull().orEmpty()
        val bonded = runCatching { adapter.bondedDevices }.getOrNull().orEmpty()
        (connectedGatt + bonded).forEach { dev ->
            val addr = dev.address ?: return@forEach
            val name = runCatching { dev.name }.getOrNull()?.takeIf { it.isNotBlank() } ?: return@forEach
            val looksRelevant = addr.equals(boundAddr, ignoreCase = true) ||
                (!boundName.isNullOrBlank() && name == boundName) ||
                name.contains("xiaomi", ignoreCase = true) ||
                name.contains("band", ignoreCase = true) ||
                name.contains("watch", ignoreCase = true) ||
                name.contains("miband", ignoreCase = true)
            if (looksRelevant && !scanResultsMap.containsKey(addr)) {
                upsertScannedDevice(
                    ScannedBleDevice(
                        address = addr,
                        name = name,
                        rssi = -50,
                        hasHeartRateService = false,
                        lastSeenMs = System.currentTimeMillis()
                    )
                )
            }
        }
    }

    private fun upsertScannedDevice(entry: ScannedBleDevice) {
        scanResultsMap[entry.address] = entry
        _scannedDevices.value = scanResultsMap.values
            .sortedWith(
                compareByDescending<ScannedBleDevice> { it.hasHeartRateService }
                    .thenByDescending { it.isXiaomiLike }
                    .thenByDescending { it.rssi }
            )
    }

    fun connectToDevice(address: String, displayName: String? = null) {
        if (!hasBlePermissions()) {
            log("BLE", "缺少蓝牙连接权限", isError = true)
            return
        }
        val adapter = bluetoothAdapter
        if (adapter == null || !adapter.isEnabled) {
            updateSnapshot { it.copy(bleState = BleConnectionState.BLUETOOTH_OFF) }
            return
        }

        manualDisconnect = false
        hasReceivedSampleInEpoch = false
        setMockMode(false)
        reconnectJob?.cancel()
        serviceRetryJob?.cancel()
        wakeCheckJob?.cancel()
        stopScan()

        val epoch = connectEpoch.incrementAndGet()
        closeGattOnly()

        val device = runCatching { adapter.getRemoteDevice(address) }.getOrNull()
        if (device == null) {
            log("BLE", "无效的蓝牙地址: $address", isError = true)
            return
        }

        val resolvedName = displayName?.takeIf { it.isNotBlank() }
            ?: runCatching { device.name }.getOrNull()
            ?: address

        // Remember target for RPA MAC rotation fallback
        prefs.edit().putString(KEY_BOUND_ADDR, address).putString(KEY_BOUND_NAME, resolvedName).apply()
        _boundDeviceAddress.value = address
        _boundDeviceName.value = resolvedName

        resetSessionStats()
        updateSnapshot {
            it.copy(
                bleState = BleConnectionState.CONNECTING,
                connected = false,
                stale = true,
                deviceName = resolvedName,
                deviceAddress = address
            )
        }
        log("BLE", "正在连接 $resolvedName ($address)...")

        activeGatt = device.connectGatt(
            context,
            false,
            createGattCallback(epoch, address, resolvedName),
            BluetoothDevice.TRANSPORT_LE
        )
    }

    fun reconnectBoundDevice() {
        val addr = _boundDeviceAddress.value
        val name = _boundDeviceName.value
        if (addr.isNullOrBlank()) {
            startScan()
            return
        }
        connectToDevice(addr, name)
    }

    fun disconnect() {
        manualDisconnect = true
        stopBleInternal(if (isBluetoothEnabled()) BleConnectionState.IDLE else BleConnectionState.BLUETOOTH_OFF)
        log("BLE", "已手动断开连接")
    }

    fun setMockMode(enabled: Boolean, fixedBpm: Int? = null) {
        mockFixedBpm = fixedBpm
        mockJob?.cancel()
        mockJob = null
        if (!enabled) {
            if (_snapshot.value.mockMode) {
                updateSnapshot {
                    it.copy(
                        mockMode = false,
                        bpm = if (it.connected) it.bpm else 0,
                        stale = !it.connected
                    )
                }
                log("Mock", "已关闭模拟心率")
            }
            return
        }

        manualDisconnect = true
        closeGattOnly()
        stopScan()
        resetSessionStats()
        log("Mock", if (fixedBpm != null) "开启固定模拟心率: $fixedBpm BPM" else "开启动态模拟心率流 (用于 OBS 联调)")

        mockJob = scope.launch {
            var tick = 0
            while (isActive) {
                val bpm = mockFixedBpm ?: run {
                    val wave = sin(tick * 0.18) * 14.0 + sin(tick * 0.05) * 8.0
                    (86.0 + wave).roundToInt().coerceIn(58, 165)
                }
                val rrMs = (60_000.0 / bpm).roundToInt()
                recordSample(
                    bpm = bpm,
                    contact = true,
                    rrMs = listOf(rrMs),
                    deviceName = "Mock Xiaomi Smart Band 9 Pro",
                    address = "00:00:00:00:00:00",
                    isMock = true
                )
                tick++
                delay(1_000L)
            }
        }
    }

    private fun createGattCallback(epoch: Long, targetAddress: String, targetName: String): BluetoothGattCallback {
        return object : BluetoothGattCallback() {
            override fun onConnectionStateChange(gatt: BluetoothGatt, status: Int, newState: Int) {
                if (connectEpoch.get() != epoch) {
                    runCatching { gatt.close() }
                    return
                }
                if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                    log("BLE", "GATT 已连接，刷新服务缓存并发现心率服务 (0x180D)...")
                    runCatching { gatt.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH) }
                    refreshGattCache(gatt)
                    serviceRetryJob?.cancel()
                    serviceRetryJob = scope.launch {
                        delay(350L)
                        if (connectEpoch.get() != epoch || manualDisconnect) return@launch
                        if (!gatt.discoverServices()) {
                            log("BLE", "discoverServices() 调用返回 false，将重试", isError = true)
                            scheduleServiceRediscovery(gatt, epoch)
                        }
                    }
                } else {
                    log("BLE", "连接断开 status=$status newState=$newState", isError = status != BluetoothGatt.GATT_SUCCESS)
                    closeGattOnly()
                    if (!manualDisconnect && isBluetoothEnabled()) {
                        scheduleReconnect(targetAddress, targetName)
                    } else {
                        updateSnapshot {
                            it.copy(
                                bleState = if (isBluetoothEnabled()) BleConnectionState.IDLE else BleConnectionState.BLUETOOTH_OFF,
                                connected = false,
                                stale = true,
                                bpm = 0
                            )
                        }
                    }
                }
            }

            override fun onServicesDiscovered(gatt: BluetoothGatt, status: Int) {
                if (connectEpoch.get() != epoch) return
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    log("BLE", "服务发现失败 status=$status", isError = true)
                    scheduleReconnect(targetAddress, targetName)
                    return
                }
                val hrs = gatt.getService(BleHeartRateUuids.HEART_RATE_SERVICE)
                if (hrs == null) {
                    log("BLE", "暂未检测到 0x180D（保持连接并持续探测，支持提前或连接后再开心率广播）")
                    updateSnapshot {
                        it.copy(bleState = BleConnectionState.CONNECTING, connected = false, stale = true)
                    }
                    scheduleServiceRediscovery(gatt, epoch)
                    return
                }
                serviceRetryJob?.cancel()
                val hrm = hrs.getCharacteristic(BleHeartRateUuids.HEART_RATE_MEASUREMENT)
                if (hrm == null) {
                    log("BLE", "未发现心率测量特征 0x2A37，继续探测...", isError = true)
                    scheduleServiceRediscovery(gatt, epoch)
                    return
                }
                val notifyOk = gatt.setCharacteristicNotification(hrm, true)
                val cccd = hrm.getDescriptor(BleHeartRateUuids.CLIENT_CHARACTERISTIC_CONFIG)
                if (cccd == null) {
                    log("BLE", "未找到 CCCD (0x2902)，尝试直接监听", isError = true)
                    lastPacketMs = System.currentTimeMillis()
                    updateSnapshot {
                        it.copy(bleState = BleConnectionState.CONNECTED, connected = true, stale = true)
                    }
                    return
                }
                val cccdValue = if ((hrm.properties and BluetoothGattCharacteristic.PROPERTY_NOTIFY) != 0) {
                    BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                } else {
                    BluetoothGattDescriptor.ENABLE_INDICATION_VALUE
                }
                val writeStarted = writeEnableNotifications(gatt, cccd, cccdValue)
                log("BLE", "已请求开启 0x2A37 通知 (notify=$notifyOk, cccd=$writeStarted)")
            }

            override fun onServiceChanged(gatt: BluetoothGatt) {
                if (connectEpoch.get() != epoch) return
                log("BLE", "检测到手环 GATT 服务变化，重新刷新并订阅 0x180D...")
                refreshGattCache(gatt)
                scope.launch {
                    delay(250L)
                    if (connectEpoch.get() == epoch && !manualDisconnect) {
                        runCatching { gatt.discoverServices() }
                    }
                }
            }

            override fun onDescriptorWrite(gatt: BluetoothGatt, descriptor: BluetoothGattDescriptor, status: Int) {
                if (connectEpoch.get() != epoch) return
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    lastPacketMs = System.currentTimeMillis()
                    updateSnapshot {
                        it.copy(
                            bleState = BleConnectionState.CONNECTED,
                            connected = true,
                            stale = true,
                            deviceName = runCatching { gatt.device?.name }.getOrNull() ?: targetName,
                            deviceAddress = targetAddress
                        )
                    }
                    log("BLE", "订阅 0x2A37 成功！等待手环发送实时心率...")
                    scheduleNotificationWakeup(gatt, epoch)
                } else {
                    log("BLE", "写入 CCCD 失败 status=$status (若提示加密/认证，请先在系统蓝牙配对)", isError = true)
                    scheduleReconnect(targetAddress, targetName)
                }
            }

            @Deprecated("Used on Android < 13")
            override fun onCharacteristicChanged(gatt: BluetoothGatt, characteristic: BluetoothGattCharacteristic) {
                if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) {
                    @Suppress("DEPRECATION")
                    val bytes = characteristic.value ?: return
                    onRawMeasurement(epoch, gatt, characteristic, bytes)
                }
            }

            override fun onCharacteristicChanged(
                gatt: BluetoothGatt,
                characteristic: BluetoothGattCharacteristic,
                value: ByteArray
            ) {
                onRawMeasurement(epoch, gatt, characteristic, value)
            }
        }
    }

    private fun onRawMeasurement(
        epoch: Long,
        gatt: BluetoothGatt,
        characteristic: BluetoothGattCharacteristic,
        value: ByteArray
    ) {
        if (connectEpoch.get() != epoch) return
        if (characteristic.uuid != BleHeartRateUuids.HEART_RATE_MEASUREMENT) return
        hasReceivedSampleInEpoch = true
        wakeCheckJob?.cancel()
        val sample = HeartRateParser.parse(value) ?: return
        val devName = runCatching { gatt.device?.name }.getOrNull() ?: _snapshot.value.deviceName
        val devAddr = gatt.device?.address ?: _snapshot.value.deviceAddress
        recordSample(
            bpm = sample.bpm,
            contact = sample.sensorContactDetected,
            rrMs = sample.rrIntervalsMs,
            deviceName = devName,
            address = devAddr,
            isMock = false
        )
    }

    private fun refreshGattCache(gatt: BluetoothGatt) {
        runCatching {
            val method = gatt.javaClass.getMethod("refresh")
            method.invoke(gatt)
        }
    }

    private fun scheduleServiceRediscovery(gatt: BluetoothGatt, epoch: Long) {
        serviceRetryJob?.cancel()
        serviceRetryJob = scope.launch {
            delay(2_500L)
            if (isActive && connectEpoch.get() == epoch && !manualDisconnect && activeGatt === gatt) {
                refreshGattCache(gatt)
                delay(250L)
                if (connectEpoch.get() == epoch && !manualDisconnect) {
                    runCatching { gatt.discoverServices() }
                }
            }
        }
    }

    private fun scheduleNotificationWakeup(gatt: BluetoothGatt, epoch: Long) {
        wakeCheckJob?.cancel()
        wakeCheckJob = scope.launch {
            delay(5_000L)
            if (!isActive || connectEpoch.get() != epoch || manualDisconnect || hasReceivedSampleInEpoch) {
                return@launch
            }
            val hrs = gatt.getService(BleHeartRateUuids.HEART_RATE_SERVICE) ?: return@launch
            val hrm = hrs.getCharacteristic(BleHeartRateUuids.HEART_RATE_MEASUREMENT) ?: return@launch
            val cccd = hrm.getDescriptor(BleHeartRateUuids.CLIENT_CHARACTERISTIC_CONFIG) ?: return@launch
            val cccdValue = if ((hrm.properties and BluetoothGattCharacteristic.PROPERTY_NOTIFY) != 0) {
                BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
            } else {
                BluetoothGattDescriptor.ENABLE_INDICATION_VALUE
            }
            log("BLE", "5s 未收到首包，重新激活 0x2A37 通知订阅...")
            gatt.setCharacteristicNotification(hrm, true)
            writeEnableNotifications(gatt, cccd, cccdValue)
        }
    }

    private fun writeEnableNotifications(
        gatt: BluetoothGatt,
        descriptor: BluetoothGattDescriptor,
        value: ByteArray
    ): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            gatt.writeDescriptor(descriptor, value) == BluetoothStatusCodes.SUCCESS
        } else {
            @Suppress("DEPRECATION")
            descriptor.value = value
            @Suppress("DEPRECATION")
            gatt.writeDescriptor(descriptor)
        }
    }

    private fun scheduleReconnect(lastAddress: String, targetName: String) {
        if (manualDisconnect || !isBluetoothEnabled()) return
        reconnectJob?.cancel()
        val epoch = connectEpoch.get()
        reconnectJob = scope.launch {
            var delayMs = 2_000L
            while (isActive && !manualDisconnect && connectEpoch.get() == epoch && isBluetoothEnabled()) {
                updateSnapshot {
                    it.copy(
                        bleState = BleConnectionState.RECONNECTING,
                        connected = false,
                        stale = true
                    )
                }
                log("BLE", "${delayMs / 1000}s 后尝试重连 $targetName (兼容随机 MAC 轮转)...")
                delay(delayMs)
                if (manualDisconnect || connectEpoch.get() != epoch) break

                val foundAddr = scanOnceForMatchingDevice(lastAddress, targetName) ?: lastAddress
                connectByAddressOnReconnect(foundAddr, targetName)
                break
            }
        }
    }

    private suspend fun scanOnceForMatchingDevice(lastAddress: String, targetName: String): String? {
        if (!hasBlePermissions() || !isBluetoothEnabled()) return null
        val scanner = bluetoothAdapter?.bluetoothLeScanner ?: return null
        var matchedAddress: String? = null
        val cb = object : ScanCallback() {
            override fun onScanResult(callbackType: Int, result: ScanResult) {
                val dev = result.device ?: return
                val addr = dev.address ?: return
                val name = result.scanRecord?.deviceName ?: runCatching { dev.name }.getOrNull()
                if (addr.equals(lastAddress, ignoreCase = true) ||
                    (targetName.isNotBlank() && name != null && name == targetName)
                ) {
                    matchedAddress = addr
                }
            }
        }
        val filter = listOf(
            ScanFilter.Builder().setServiceUuid(ParcelUuid(BleHeartRateUuids.HEART_RATE_SERVICE)).build()
        )
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()
        runCatching { scanner.startScan(filter, settings, cb) }
        val start = System.currentTimeMillis()
        while (matchedAddress == null && System.currentTimeMillis() - start < 5_000L) {
            delay(200L)
        }
        runCatching { scanner.stopScan(cb) }
        return matchedAddress
    }

    private fun connectByAddressOnReconnect(address: String, name: String) {
        if (manualDisconnect || !isBluetoothEnabled()) return
        val adapter = bluetoothAdapter ?: return
        val epoch = connectEpoch.incrementAndGet()
        closeGattOnly()
        val device = runCatching { adapter.getRemoteDevice(address) }.getOrNull() ?: return
        updateSnapshot {
            it.copy(
                bleState = BleConnectionState.CONNECTING,
                deviceAddress = address,
                deviceName = name
            )
        }
        activeGatt = device.connectGatt(
            context,
            false,
            createGattCallback(epoch, address, name),
            BluetoothDevice.TRANSPORT_LE
        )
    }

    private fun startWatchdog() {
        watchdogJob?.cancel()
        watchdogJob = scope.launch {
            while (isActive) {
                delay(2_000L)
                val snap = _snapshot.value
                if (snap.connected && !snap.mockMode && !snap.stale) {
                    val elapsed = System.currentTimeMillis() - lastPacketMs
                    if (lastPacketMs > 0L && elapsed > STALE_TIMEOUT_MS) {
                        updateSnapshot { it.copy(stale = true) }
                        log("BLE", "超过 12s 未收到新心率包，界面降级为 --（保持连接等待恢复）")
                    }
                }
            }
        }
    }

    private fun recordSample(
        bpm: Int,
        contact: Boolean?,
        rrMs: List<Int>,
        deviceName: String?,
        address: String?,
        isMock: Boolean
    ) {
        val now = System.currentTimeMillis()
        lastPacketMs = now
        val isStale = bpm <= 0
        if (bpm > 0) {
            val prev = _stats.value
            val count = prev.sampleCount + 1
            sessionSumBpm += bpm
            val min = if (prev.sampleCount == 0) bpm else minOf(prev.minBpm, bpm)
            val max = if (prev.sampleCount == 0) bpm else maxOf(prev.maxBpm, bpm)
            _stats.value = PulseStats(
                minBpm = min,
                maxBpm = max,
                avgBpm = (sessionSumBpm / count).toInt(),
                sampleCount = count
            )
            val updatedHist = (_history.value + bpm).takeLast(MAX_HISTORY_POINTS)
            _history.value = updatedHist
            if (!isMock) {
                onPersistSample?.invoke(now, bpm)
            }
        }

        updateSnapshot {
            it.copy(
                bpm = bpm,
                sensorContact = contact,
                connected = !isMock,
                stale = isStale,
                mockMode = isMock,
                bleState = if (isMock) BleConnectionState.IDLE else BleConnectionState.CONNECTED,
                deviceName = deviceName,
                deviceAddress = address,
                rrIntervalsMs = rrMs
            )
        }
    }

    fun seedHistory(recentBpms: List<Int>) {
        if (recentBpms.isEmpty() || _history.value.isNotEmpty()) return
        _history.value = recentBpms.filter { it > 0 }.takeLast(MAX_HISTORY_POINTS)
    }

    private fun resetSessionStats() {
        sessionSumBpm = 0L
        _stats.value = PulseStats()
        _history.value = emptyList()
    }

    private fun stopBleInternal(targetState: BleConnectionState) {
        connectEpoch.incrementAndGet()
        reconnectJob?.cancel()
        reconnectJob = null
        serviceRetryJob?.cancel()
        serviceRetryJob = null
        wakeCheckJob?.cancel()
        wakeCheckJob = null
        stopScan()
        closeGattOnly()
        mockJob?.cancel()
        mockJob = null
        updateSnapshot {
            it.copy(
                bleState = targetState,
                connected = false,
                stale = true,
                mockMode = false,
                bpm = 0
            )
        }
    }

    private fun closeGattOnly() {
        val gatt = activeGatt
        activeGatt = null
        if (gatt != null) {
            runCatching { gatt.disconnect() }
            runCatching { gatt.close() }
        }
    }

    private fun updateSnapshot(transform: (PulseSnapshot) -> PulseSnapshot) {
        val next = transform(_snapshot.value).copy(
            seq = seqGen.incrementAndGet(),
            timestampMs = System.currentTimeMillis()
        )
        _snapshot.value = next
        _snapshotEvents.tryEmit(next)
    }

    fun log(tag: String, message: String, isError: Boolean = false) {
        val entry = PulseLogEntry(System.currentTimeMillis(), tag, message, isError)
        _logs.value = (_logs.value + entry).takeLast(MAX_LOG_ENTRIES)
    }

    private fun registerBtReceiver() {
        if (receiverRegistered) return
        val filter = IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED)
        ContextCompat.registerReceiver(context, btStateReceiver, filter, ContextCompat.RECEIVER_NOT_EXPORTED)
        receiverRegistered = true
    }

    fun destroy() {
        stopBleInternal(BleConnectionState.IDLE)
        watchdogJob?.cancel()
        if (receiverRegistered) {
            runCatching { context.unregisterReceiver(btStateReceiver) }
            receiverRegistered = false
        }
    }
}
