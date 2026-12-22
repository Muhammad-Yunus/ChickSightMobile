package com.example.ui

import android.content.Intent
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ExitToApp
import androidx.compose.material.icons.filled.AutoAwesome
import androidx.compose.material.icons.filled.CameraAlt
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.DarkMode
import androidx.compose.material.icons.filled.Dashboard
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.History
import androidx.compose.material.icons.filled.Inventory2
import androidx.compose.material.icons.filled.LightMode
import androidx.compose.material.icons.filled.Notifications
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.TrackChanges
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material.icons.rounded.FlutterDash
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Badge
import androidx.compose.material3.BadgedBox
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.NavigationBarItemDefaults
import androidx.compose.material3.NavigationRail
import androidx.compose.material3.NavigationRailItem
import androidx.compose.material3.NavigationRailItemDefaults
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.material3.TopAppBarDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.example.model.AlertSeverity
import com.example.model.NavSection
import com.example.ui.theme.CanaryGoldDark
import com.example.ui.theme.CanaryYellow
import com.example.ui.theme.ControlCornerShape
import com.example.ui.theme.JetBrainsMonoFontFamily
import com.example.viewmodel.ChickSightUiState
import com.example.viewmodel.ChickSightViewModel
import kotlinx.coroutines.launch
import kotlin.math.max

@Composable
fun ChickSightApp(viewModel: ChickSightViewModel) {
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()

    if (uiState.isBooting) {
        Surface(
            modifier = Modifier.fillMaxSize(),
            color = MaterialTheme.colorScheme.background,
        ) {
            Column(
                modifier = Modifier.fillMaxSize(),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center,
            ) {
                Box(
                    modifier = Modifier
                        .size(64.dp)
                        .clip(RoundedCornerShape(18.dp))
                        .background(CanaryYellow),
                    contentAlignment = Alignment.Center,
                ) {
                    Icon(
                        imageVector = Icons.Rounded.FlutterDash,
                        contentDescription = "ChickSight Mobile",
                        tint = Color(0xFF0A0A0A),
                        modifier = Modifier.size(34.dp),
                    )
                }
                Spacer(modifier = Modifier.height(16.dp))
                Text("Memuat ChickSight Mobile...", style = MaterialTheme.typography.titleMedium)
                Spacer(modifier = Modifier.height(12.dp))
                CircularProgressIndicator(color = CanaryYellow)
            }
        }
        return
    }

    if (uiState.user == null) {
        AuthScreen(
            darkMode = uiState.darkMode,
            hasUsers = uiState.hasUsers,
            backendMode = uiState.backendMode,
            nodeRedUrl = uiState.nodeRedUrl,
            submitting = uiState.authSubmitting,
            authError = uiState.authError,
            scanningServers = uiState.scanningServers,
            connectingServer = uiState.connectingServer,
            foundServers = uiState.foundServers,
            serverError = uiState.serverError,
            onToggleDark = viewModel::setDarkMode,
            onLogin = viewModel::login,
            onRegister = viewModel::register,
            onClearError = viewModel::clearAuthError,
            onScanServers = viewModel::scanNodeRedServers,
            onConnectServer = viewModel::connectNodeRed,
            onDisconnectServer = viewModel::disconnectNodeRed,
        )
        return
    }

    ChickSightMainShell(
        uiState = uiState,
        viewModel = viewModel,
    )
}

private data class NavDest(
    val section: NavSection,
    val icon: ImageVector,
)

private val PRIMARY_NAV_DESTS = listOf(
    NavDest(NavSection.OVERVIEW, Icons.Filled.Dashboard),
    NavDest(NavSection.CAMERA, Icons.Filled.CameraAlt),
    NavDest(NavSection.BATCHES, Icons.Filled.Inventory2),
    NavDest(NavSection.LOGS, Icons.Filled.History),
)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ChickSightMainShell(
    uiState: ChickSightUiState,
    viewModel: ChickSightViewModel,
) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    val snackbarHostState = remember { SnackbarHostState() }

    var searchExpanded by remember { mutableStateOf(false) }
    var alertsOpen by remember { mutableStateOf(false) }
    var accountMenuOpen by remember { mutableStateOf(false) }

    BackHandler(enabled = searchExpanded && !uiState.aiChatOpen && !alertsOpen) {
        viewModel.setSearchQuery("")
        searchExpanded = false
    }

    BackHandler(enabled = uiState.activeSection != NavSection.OVERVIEW && !uiState.aiChatOpen && !alertsOpen && !searchExpanded) {
        viewModel.setActiveSection(NavSection.OVERVIEW)
    }

    val exportCsvAction: () -> Unit = {
        scope.launch {
            val csv = viewModel.buildCsvContent()
            if (csv.isNullOrBlank()) {
                snackbarHostState.showSnackbar("Belum ada data untuk diekspor.")
            } else {
                val shareIntent = Intent(Intent.ACTION_SEND).apply {
                    type = "text/csv"
                    putExtra(Intent.EXTRA_SUBJECT, "ChickSight Mobile DOC Detection Logs.csv")
                    putExtra(Intent.EXTRA_TEXT, csv)
                }
                context.startActivity(Intent.createChooser(shareIntent, "Bagikan Laporan CSV ChickSight Mobile"))
            }
        }
    }

    BoxWithConstraints(modifier = Modifier.fillMaxSize()) {
        val isExpanded = maxWidth >= 840.dp

        Scaffold(
            contentWindowInsets = WindowInsets.safeDrawing,
            snackbarHost = { SnackbarHost(snackbarHostState) },
            topBar = {
                TopAppBar(
                    colors = TopAppBarDefaults.topAppBarColors(
                        containerColor = MaterialTheme.colorScheme.background,
                        titleContentColor = MaterialTheme.colorScheme.onBackground,
                    ),
                    title = {
                        if (searchExpanded) {
                            OutlinedTextField(
                                value = uiState.searchQuery,
                                onValueChange = viewModel::setSearchQuery,
                                placeholder = { Text("Cari sesi, jalur prosotan...") },
                                singleLine = true,
                                shape = ControlCornerShape,
                                colors = OutlinedTextFieldDefaults.colors(
                                    focusedBorderColor = CanaryYellow,
                                    unfocusedBorderColor = MaterialTheme.colorScheme.outline,
                                ),
                                trailingIcon = {
                                    IconButton(onClick = {
                                        viewModel.setSearchQuery("")
                                        searchExpanded = false
                                    }) {
                                        Icon(Icons.Filled.Close, contentDescription = "Tutup pencarian")
                                    }
                                },
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .testTag("topbar_search_input"),
                            )
                        } else {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(10.dp),
                                modifier = Modifier
                                    .clip(RoundedCornerShape(12.dp))
                                    .clickable { viewModel.setActiveSection(NavSection.OVERVIEW) }
                                    .padding(vertical = 4.dp, horizontal = 2.dp),
                            ) {
                                Box(
                                    modifier = Modifier
                                        .size(34.dp)
                                        .clip(RoundedCornerShape(10.dp))
                                        .background(CanaryYellow),
                                    contentAlignment = Alignment.Center,
                                ) {
                                    Icon(
                                        imageVector = Icons.Rounded.FlutterDash,
                                        contentDescription = "Beranda ChickSight Mobile",
                                        tint = Color(0xFF0A0A0A),
                                        modifier = Modifier.size(20.dp),
                                    )
                                }
                                Column {
                                    Text(
                                        text = "ChickSight Mobile",
                                        style = MaterialTheme.typography.titleMedium,
                                        fontWeight = FontWeight.SemiBold,
                                        maxLines = 1,
                                    )
                                    Text(
                                        text = uiState.activeSection.label,
                                        style = MaterialTheme.typography.labelSmall,
                                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                                        maxLines = 1,
                                    )
                                }
                            }
                        }
                    },
                    actions = {
                        if (!searchExpanded) {
                            IconButton(
                                onClick = { searchExpanded = true },
                                modifier = Modifier.testTag("topbar_search_button"),
                            ) {
                                Icon(Icons.Filled.Search, contentDescription = "Cari sesi dan log")
                            }
                        }

                        // AI Inspector button
                        Surface(
                            shape = ControlCornerShape,
                            color = CanaryYellow,
                            shadowElevation = 2.dp,
                            modifier = Modifier
                                .height(48.dp)
                                .padding(vertical = 4.dp)
                                .clip(ControlCornerShape)
                                .clickable { viewModel.setAiChatOpen(true) }
                                .testTag("topbar_ai_button"),
                        ) {
                            Row(
                                modifier = Modifier.padding(horizontal = 12.dp),
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                            ) {
                                Icon(
                                    Icons.Filled.AutoAwesome,
                                    contentDescription = "Buka AI Inspector",
                                    tint = Color(0xFF0A0A0A),
                                    modifier = Modifier.size(16.dp),
                                )
                                Text(
                                    text = "AI",
                                    style = MaterialTheme.typography.labelLarge,
                                    color = Color(0xFF0A0A0A),
                                )
                            }
                        }

                        // Notifications Bell
                        val unreadCount = uiState.dashboard?.unreadAlertsCount ?: 0
                        IconButton(
                            onClick = { alertsOpen = true },
                            modifier = Modifier.testTag("topbar_alerts_button"),
                        ) {
                            BadgedBox(
                                badge = {
                                    if (unreadCount > 0) {
                                        Badge(containerColor = CanaryYellow, contentColor = Color(0xFF0A0A0A)) {
                                            Text(if (unreadCount > 9) "9+" else unreadCount.toString())
                                        }
                                    }
                                }
                            ) {
                                Icon(Icons.Filled.Notifications, contentDescription = "Notifikasi Sistem")
                            }
                        }

                        // Account Avatar & Overflow Menu
                        Box {
                            val initials = uiState.user?.name
                                ?.split(" ")
                                ?.take(2)
                                ?.mapNotNull { it.firstOrNull()?.uppercaseChar() }
                                ?.joinToString("")
                                ?.ifBlank { "OP" } ?: "OP"

                            IconButton(
                                onClick = { accountMenuOpen = true },
                                modifier = Modifier.testTag("topbar_account_button"),
                            ) {
                                Box(
                                    modifier = Modifier
                                        .size(34.dp)
                                        .clip(CircleShape)
                                        .background(CanaryYellow),
                                    contentAlignment = Alignment.Center,
                                ) {
                                    Text(
                                        text = initials,
                                        style = MaterialTheme.typography.labelMedium,
                                        fontWeight = FontWeight.Bold,
                                        color = Color(0xFF0A0A0A),
                                    )
                                }
                            }

                            DropdownMenu(
                                expanded = accountMenuOpen,
                                onDismissRequest = { accountMenuOpen = false },
                            ) {
                                Column(modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp)) {
                                    Text(
                                        text = uiState.user?.name ?: "Operator",
                                        style = MaterialTheme.typography.titleSmall,
                                    )
                                    Text(
                                        text = "${uiState.user?.email ?: ""} · ${uiState.user?.role ?: "operator"}",
                                        style = MaterialTheme.typography.labelSmall,
                                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    )
                                }
                                HorizontalDivider()
                                DropdownMenuItem(
                                    text = { Text("Pengaturan Hitungan") },
                                    leadingIcon = { Icon(Icons.Filled.Tune, contentDescription = null) },
                                    onClick = {
                                        accountMenuOpen = false
                                        viewModel.setActiveSection(NavSection.THRESHOLDS)
                                    },
                                )
                                DropdownMenuItem(
                                    text = { Text("Unduh Laporan CSV") },
                                    leadingIcon = { Icon(Icons.Filled.Download, contentDescription = null) },
                                    onClick = {
                                        accountMenuOpen = false
                                        exportCsvAction()
                                    },
                                )
                                DropdownMenuItem(
                                    text = { Text(if (uiState.darkMode) "Ganti ke Mode Terang" else "Ganti ke Mode Gelap") },
                                    leadingIcon = {
                                        Icon(
                                            if (uiState.darkMode) Icons.Filled.LightMode else Icons.Filled.DarkMode,
                                            contentDescription = null,
                                        )
                                    },
                                    onClick = {
                                        accountMenuOpen = false
                                        viewModel.setDarkMode(!uiState.darkMode)
                                    },
                                )
                                DropdownMenuItem(
                                    text = { Text("Muat Ulang Data") },
                                    leadingIcon = { Icon(Icons.Filled.Refresh, contentDescription = null) },
                                    onClick = {
                                        accountMenuOpen = false
                                        viewModel.refreshAllData()
                                    },
                                )
                                HorizontalDivider()
                                DropdownMenuItem(
                                    text = { Text("Keluar", color = MaterialTheme.colorScheme.error) },
                                    leadingIcon = {
                                        Icon(
                                            Icons.AutoMirrored.Filled.ExitToApp,
                                            contentDescription = null,
                                            tint = MaterialTheme.colorScheme.error,
                                        )
                                    },
                                    onClick = {
                                        accountMenuOpen = false
                                        viewModel.logout()
                                    },
                                )
                            }
                        }
                    },
                )
            },
            bottomBar = {
                if (!isExpanded) {
                    NavigationBar(
                        containerColor = MaterialTheme.colorScheme.surface,
                        tonalElevation = 3.dp,
                    ) {
                        PRIMARY_NAV_DESTS.forEach { dest ->
                            val selected = uiState.activeSection == dest.section
                            NavigationBarItem(
                                selected = selected,
                                onClick = { viewModel.setActiveSection(dest.section) },
                                icon = { Icon(dest.icon, contentDescription = dest.section.label) },
                                label = { Text(dest.section.shortLabel, maxLines = 1, overflow = TextOverflow.Ellipsis) },
                                colors = NavigationBarItemDefaults.colors(
                                    selectedIconColor = Color(0xFF0A0A0A),
                                    selectedTextColor = MaterialTheme.colorScheme.onSurface,
                                    indicatorColor = CanaryYellow,
                                    unselectedIconColor = MaterialTheme.colorScheme.onSurfaceVariant,
                                    unselectedTextColor = MaterialTheme.colorScheme.onSurfaceVariant,
                                ),
                                modifier = Modifier.testTag("nav_${dest.section.name.lowercase()}"),
                            )
                        }
                    }
                }
            },
        ) { innerPadding ->
            Row(
                modifier = Modifier
                    .fillMaxSize()
                    .padding(innerPadding),
            ) {
                if (isExpanded) {
                    NavigationRail(
                        containerColor = MaterialTheme.colorScheme.surface,
                        modifier = Modifier.fillMaxHeight(),
                    ) {
                        Spacer(modifier = Modifier.height(12.dp))
                        (PRIMARY_NAV_DESTS + NavDest(NavSection.THRESHOLDS, Icons.Filled.Tune)).forEach { dest ->
                            val selected = uiState.activeSection == dest.section
                            NavigationRailItem(
                                selected = selected,
                                onClick = { viewModel.setActiveSection(dest.section) },
                                icon = { Icon(dest.icon, contentDescription = dest.section.label) },
                                label = { Text(dest.section.shortLabel) },
                                colors = NavigationRailItemDefaults.colors(
                                    selectedIconColor = Color(0xFF0A0A0A),
                                    indicatorColor = CanaryYellow,
                                ),
                                modifier = Modifier.testTag("rail_${dest.section.name.lowercase()}"),
                            )
                        }
                    }
                }

                Box(
                    modifier = Modifier
                        .weight(1f)
                        .fillMaxSize(),
                    contentAlignment = Alignment.TopCenter,
                ) {
                    val dash = uiState.dashboard
                    if (uiState.loadingData && dash == null) {
                        Column(
                            modifier = Modifier.fillMaxSize(),
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.Center,
                        ) {
                            CircularProgressIndicator(color = CanaryYellow)
                            Spacer(modifier = Modifier.height(12.dp))
                            Text("Memuat data prosotan DOC...", style = MaterialTheme.typography.bodyMedium)
                        }
                    } else if (dash == null) {
                        Column(
                            modifier = Modifier
                                .fillMaxSize()
                                .padding(24.dp),
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.Center,
                        ) {
                            Text(
                                text = uiState.loadError ?: "Gagal memuat data hatchery.",
                                style = MaterialTheme.typography.bodyMedium,
                                color = MaterialTheme.colorScheme.error,
                            )
                            Spacer(modifier = Modifier.height(12.dp))
                            Button(
                                onClick = viewModel::refreshAllData,
                                shape = ControlCornerShape,
                                colors = ButtonDefaults.buttonColors(containerColor = CanaryYellow, contentColor = Color(0xFF0A0A0A)),
                                modifier = Modifier.height(48.dp),
                            ) {
                                Text("Coba Lagi")
                            }
                        }
                    } else {
                        val contentModifier = Modifier
                            .widthIn(max = if (isExpanded) 1280.dp else 720.dp)
                            .fillMaxSize()
                            .verticalScroll(rememberScrollState())
                            .padding(PaddingValues(horizontal = 16.dp, vertical = 14.dp))

                        Column(
                            modifier = contentModifier,
                            verticalArrangement = Arrangement.spacedBy(16.dp),
                        ) {
                            AnimatedVisibility(visible = !uiState.loadError.isNullOrBlank()) {
                                Surface(
                                    shape = RoundedCornerShape(14.dp),
                                    color = MaterialTheme.colorScheme.errorContainer,
                                    modifier = Modifier.fillMaxWidth(),
                                ) {
                                    Text(
                                        text = uiState.loadError.orEmpty(),
                                        style = MaterialTheme.typography.bodySmall,
                                        color = MaterialTheme.colorScheme.onErrorContainer,
                                        modifier = Modifier.padding(12.dp),
                                    )
                                }
                            }

                            when (uiState.activeSection) {
                                NavSection.OVERVIEW -> {
                                    OverviewBentoDashboard(
                                        uiState = uiState,
                                        isExpanded = isExpanded,
                                        viewModel = viewModel,
                                    )
                                }
                                NavSection.CAMERA -> {
                                    CameraCalibrationView(
                                        config = dash.cameraConfig,
                                        liveFrame = uiState.liveFrame,
                                        displayBitmap = uiState.liveBitmap ?: uiState.mjpegBitmap,
                                        streamSettings = uiState.streamSettings,
                                        rtspStatus = uiState.rtspStatus,
                                        rtspReloadNonce = uiState.rtspReloadNonce,
                                        mqttStatus = uiState.mqttStatus,
                                        directWsConnected = uiState.directWsConnected,
                                        directWsError = uiState.directWsError,
                                        scanningCameras = uiState.scanningCameras,
                                        hasScannedCameras = uiState.hasScannedCameras,
                                        discoveredCameras = uiState.discoveredCameras,
                                        pairingCameraId = uiState.pairingCameraId,
                                        cameraStatusMsg = uiState.cameraStatusMsg,
                                        cameraErrorMsg = uiState.cameraErrorMsg,
                                        backendMode = uiState.backendMode,
                                        nodeRedUrl = uiState.nodeRedUrl,
                                        scanningServers = uiState.scanningServers,
                                        connectingServer = uiState.connectingServer,
                                        foundServers = uiState.foundServers,
                                        serverError = uiState.serverError,
                                        onRtspStatusChange = viewModel::updateRtspStatus,
                                        onSaveStreamSettings = viewModel::saveStreamSettings,
                                        onScanCameras = viewModel::scanCameras,
                                        onPairCamera = viewModel::pairCamera,
                                        onReconnectDirectWs = viewModel::reconnectDirectWs,
                                        onSaveManualCamera = viewModel::saveManualCamera,
                                        onSaveLineConfig = { orient, pos, dir, onDone ->
                                            viewModel.saveCountingLine(orient, pos, dir) { msg ->
                                                onDone(msg)
                                            }
                                        },
                                        onScanNodeRed = viewModel::scanNodeRedServers,
                                        onConnectNodeRed = viewModel::connectNodeRed,
                                        onDisconnectNodeRed = viewModel::disconnectNodeRed,
                                    )
                                }
                                NavSection.BATCHES -> {
                                    BatchesView(
                                        batches = uiState.batches,
                                        searchQuery = uiState.searchQuery,
                                        defaultCapacity = dash.cameraConfig.targetBoxCapacity,
                                        onCreateBatch = viewModel::createBatch,
                                        onUpdateStatus = viewModel::updateBatchStatus,
                                        onDeleteBatch = viewModel::deleteBatch,
                                    )
                                }
                                NavSection.THRESHOLDS -> {
                                    ThresholdsView(
                                        config = dash.cameraConfig,
                                        onSaveThresholds = viewModel::saveThresholds,
                                    )
                                }
                                NavSection.LOGS -> {
                                    DetectionLogsView(
                                        snapshots = uiState.snapshots,
                                        searchQuery = uiState.searchQuery,
                                        onExportCsv = exportCsvAction,
                                    )
                                }
                            }
                            Spacer(modifier = Modifier.height(12.dp))
                        }
                    }
                }
            }
        }
    }

    if (uiState.aiChatOpen) {
        AiAssistantSheet(
            messages = uiState.aiMessages,
            loading = uiState.aiLoading,
            error = uiState.aiError,
            includeFrame = uiState.aiIncludeFrame,
            liveFrame = uiState.liveFrame,
            backendMode = uiState.backendMode,
            onToggleIncludeFrame = viewModel::toggleAiIncludeFrame,
            onSendQuestion = viewModel::sendAiQuestion,
            onClearMessages = viewModel::clearAiMessages,
            onDismiss = { viewModel.setAiChatOpen(false) },
        )
    }

    if (alertsOpen) {
        BackHandler { alertsOpen = false }
        val alerts = uiState.dashboard?.alerts.orEmpty()
        AlertDialog(
            onDismissRequest = { alertsOpen = false },
            title = { Text("Notifikasi Sistem") },
            text = {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .heightIn(min = 80.dp, max = 340.dp)
                        .verticalScroll(rememberScrollState()),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    if (alerts.isEmpty()) {
                        Text(
                            text = "Semua jalur prosotan berjalan normal, belum ada peringatan.",
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    } else {
                        alerts.forEach { alert ->
                            Surface(
                                shape = RoundedCornerShape(12.dp),
                                color = if (alert.isRead) {
                                    MaterialTheme.colorScheme.surfaceVariant
                                } else {
                                    MaterialTheme.colorScheme.primaryContainer.copy(alpha = 0.55f)
                                },
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .border(
                                        1.dp,
                                        if (alert.severity == AlertSeverity.CRITICAL) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.outline,
                                        RoundedCornerShape(12.dp),
                                    ),
                            ) {
                                Column(
                                    modifier = Modifier.padding(10.dp),
                                    verticalArrangement = Arrangement.spacedBy(2.dp),
                                ) {
                                    Text(alert.title, style = MaterialTheme.typography.titleSmall)
                                    Text(
                                        alert.message,
                                        style = MaterialTheme.typography.bodySmall,
                                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                                    )
                                }
                            }
                        }
                    }
                }
            },
            confirmButton = {
                if ((uiState.dashboard?.unreadAlertsCount ?: 0) > 0) {
                    TextButton(
                        onClick = viewModel::markAllAlertsRead,
                        shape = ControlCornerShape,
                    ) {
                        Text("Tandai dibaca", color = CanaryGoldDark)
                    }
                }
            },
            dismissButton = {
                TextButton(
                    onClick = { alertsOpen = false },
                    shape = ControlCornerShape,
                ) {
                    Text("Tutup")
                }
            },
        )
    }
}

@Composable
private fun OverviewBentoDashboard(
    uiState: ChickSightUiState,
    isExpanded: Boolean,
    viewModel: ChickSightViewModel,
) {
    val dash = uiState.dashboard ?: return
    val frameCount = uiState.liveFrame?.totalCount ?: dash.latestSnapshot?.totalCount ?: 0
    val sessionCrossed = max(uiState.sessionCrossedCount, dash.activeBatch?.countedTotal ?: 0)
    val todayTotal = dash.todayTotalCounted
    val targetCap = dash.activeBatch?.targetCount ?: dash.cameraConfig.targetBoxCapacity
    val remainingTarget = max(0, targetCap - sessionCrossed)

    val latestMs = uiState.liveFrame?.inferenceMs ?: dash.latestSnapshot?.inferenceMs ?: 0.0
    val latestFps = uiState.liveFrame?.fps ?: dash.latestSnapshot?.fps ?: 0.0
    val latestConf = uiState.liveFrame?.avgConfidence ?: dash.latestSnapshot?.avgConfidence ?: 0.0

    val displayBitmap = uiState.liveBitmap ?: uiState.mjpegBitmap

    if (isExpanded) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(16.dp),
        ) {
            Column(
                modifier = Modifier.weight(1.35f),
                verticalArrangement = Arrangement.spacedBy(16.dp),
            ) {
                LiveCameraHero(
                    config = dash.cameraConfig,
                    activeBatch = dash.activeBatch,
                    liveFrame = uiState.liveFrame,
                    displayBitmap = displayBitmap,
                    streamSettings = uiState.streamSettings,
                    rtspStatus = uiState.rtspStatus,
                    rtspReloadNonce = uiState.rtspReloadNonce,
                    mqttStatus = uiState.mqttStatus,
                    clockSkewMs = uiState.clockSkewMs,
                    sessionCrossedCount = sessionCrossed,
                    wsConnected = uiState.wsConnected,
                    directWsConnected = uiState.directWsConnected,
                    mjpegLoaded = uiState.mjpegLoaded,
                    savingSnapshot = uiState.savingSnapshot,
                    onRtspStatusChange = viewModel::updateRtspStatus,
                    onSaveSnapshot = viewModel::saveManualSnapshot,
                    onOpenCameraSetup = { viewModel.setActiveSection(NavSection.CAMERA) },
                    onResetCounter = viewModel::resetSessionCounter,
                )

                InferencePerformanceCard(
                    latestMs = latestMs,
                    latestFps = latestFps,
                    latestConf = latestConf,
                    recentSnapshots = dash.recentSnapshots,
                    onOpenThresholds = { viewModel.setActiveSection(NavSection.THRESHOLDS) },
                )
                ConfidenceTimelineCard(
                    latestConf = latestConf,
                    recentSnapshots = dash.recentSnapshots,
                    onOpenLogs = { viewModel.setActiveSection(NavSection.LOGS) },
                )
            }

            Column(
                modifier = Modifier.weight(1f),
                verticalArrangement = Arrangement.spacedBy(16.dp),
            ) {
                MetricCardsGrid(
                    frameCount = frameCount,
                    sessionCrossed = sessionCrossed,
                    todayTotal = todayTotal,
                    remainingTarget = remainingTarget,
                    activeBatchCode = dash.activeBatch?.batchCode ?: "Sesi Default",
                    targetCap = targetCap,
                    onOpenCamera = { viewModel.setActiveSection(NavSection.CAMERA) },
                    onOpenBatches = { viewModel.setActiveSection(NavSection.BATCHES) },
                    onOpenLogs = { viewModel.setActiveSection(NavSection.LOGS) },
                    onOpenThresholds = { viewModel.setActiveSection(NavSection.THRESHOLDS) },
                )
                BatchTrendCard(
                    todayTotal = todayTotal,
                    dailyTrend = dash.dailyTrend,
                    onOpenBatches = { viewModel.setActiveSection(NavSection.BATCHES) },
                )
                TodayThroughputCard(
                    todayTotal = todayTotal,
                    batchesCount = dash.batchesCount,
                    recentSnapshots = dash.recentSnapshots,
                    onOpenLogs = { viewModel.setActiveSection(NavSection.LOGS) },
                )
            }
        }
    } else {
        LiveCameraHero(
            config = dash.cameraConfig,
            activeBatch = dash.activeBatch,
            liveFrame = uiState.liveFrame,
            displayBitmap = displayBitmap,
            streamSettings = uiState.streamSettings,
            rtspStatus = uiState.rtspStatus,
            rtspReloadNonce = uiState.rtspReloadNonce,
            mqttStatus = uiState.mqttStatus,
            clockSkewMs = uiState.clockSkewMs,
            sessionCrossedCount = sessionCrossed,
            wsConnected = uiState.wsConnected,
            directWsConnected = uiState.directWsConnected,
            mjpegLoaded = uiState.mjpegLoaded,
            savingSnapshot = uiState.savingSnapshot,
            onRtspStatusChange = viewModel::updateRtspStatus,
            onSaveSnapshot = viewModel::saveManualSnapshot,
            onOpenCameraSetup = { viewModel.setActiveSection(NavSection.CAMERA) },
            onResetCounter = viewModel::resetSessionCounter,
        )

        MetricCardsGrid(
            frameCount = frameCount,
            sessionCrossed = sessionCrossed,
            todayTotal = todayTotal,
            remainingTarget = remainingTarget,
            activeBatchCode = dash.activeBatch?.batchCode ?: "Sesi Default",
            targetCap = targetCap,
            onOpenCamera = { viewModel.setActiveSection(NavSection.CAMERA) },
            onOpenBatches = { viewModel.setActiveSection(NavSection.BATCHES) },
            onOpenLogs = { viewModel.setActiveSection(NavSection.LOGS) },
            onOpenThresholds = { viewModel.setActiveSection(NavSection.THRESHOLDS) },
        )

        BatchTrendCard(
            todayTotal = todayTotal,
            dailyTrend = dash.dailyTrend,
            onOpenBatches = { viewModel.setActiveSection(NavSection.BATCHES) },
        )

        TodayThroughputCard(
            todayTotal = todayTotal,
            batchesCount = dash.batchesCount,
            recentSnapshots = dash.recentSnapshots,
            onOpenLogs = { viewModel.setActiveSection(NavSection.LOGS) },
        )

        InferencePerformanceCard(
            latestMs = latestMs,
            latestFps = latestFps,
            latestConf = latestConf,
            recentSnapshots = dash.recentSnapshots,
            onOpenThresholds = { viewModel.setActiveSection(NavSection.THRESHOLDS) },
        )

        ConfidenceTimelineCard(
            latestConf = latestConf,
            recentSnapshots = dash.recentSnapshots,
            onOpenLogs = { viewModel.setActiveSection(NavSection.LOGS) },
        )
    }
}

@Composable
private fun MetricCardsGrid(
    frameCount: Int,
    sessionCrossed: Int,
    todayTotal: Int,
    remainingTarget: Int,
    activeBatchCode: String,
    targetCap: Int,
    onOpenCamera: () -> Unit,
    onOpenBatches: () -> Unit,
    onOpenLogs: () -> Unit,
    onOpenThresholds: () -> Unit,
) {
    Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            MetricCard(
                title = "Di Prosotan",
                subtitle = "Terlihat di kamera",
                value = frameCount.toString(),
                unit = "ekor",
                icon = Icons.Filled.CameraAlt,
                highlight = frameCount > 0,
                testTag = "metric_on_chute",
                modifier = Modifier.weight(1f),
                onClick = onOpenCamera,
            )
            MetricCard(
                title = "Total Sesi",
                subtitle = activeBatchCode,
                value = sessionCrossed.toString(),
                unit = "ekor",
                icon = Icons.Filled.Inventory2,
                highlight = sessionCrossed > 0,
                testTag = "metric_session_total",
                modifier = Modifier.weight(1f),
                onClick = onOpenBatches,
            )
        }
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            MetricCard(
                title = "Total Hari Ini",
                subtitle = "Akumulasi harian",
                value = todayTotal.toString(),
                unit = "ekor",
                icon = Icons.Filled.Speed,
                highlight = false,
                testTag = "metric_today_total",
                modifier = Modifier.weight(1f),
                onClick = onOpenLogs,
            )
            MetricCard(
                title = "Sisa Target",
                subtitle = "Target $targetCap ekor",
                value = remainingTarget.toString(),
                unit = "ekor",
                icon = Icons.Filled.TrackChanges,
                highlight = false,
                testTag = "metric_remaining_target",
                modifier = Modifier.weight(1f),
                onClick = onOpenThresholds,
            )
        }
    }
}
