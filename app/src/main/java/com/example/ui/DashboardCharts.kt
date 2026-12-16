package com.example.ui

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ShowChart
import androidx.compose.material.icons.automirrored.filled.TrendingUp
import androidx.compose.material.icons.filled.ArrowOutward
import androidx.compose.material.icons.filled.BarChart
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.model.DailyTrendItem
import com.example.model.DetectionSnapshot
import com.example.ui.theme.AlertWarningAmber
import com.example.ui.theme.CanaryAmber
import com.example.ui.theme.CanaryGoldDark
import com.example.ui.theme.CanaryYellow
import com.example.ui.theme.JetBrainsMonoFontFamily
import com.example.util.DateTimeCompat
import java.util.Locale
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

@Composable
fun MetricCard(
    title: String,
    subtitle: String,
    value: String,
    unit: String,
    icon: ImageVector,
    highlight: Boolean = false,
    testTag: String,
    modifier: Modifier = Modifier,
    onClick: () -> Unit,
) {
    Surface(
        modifier = modifier
            .height(136.dp)
            .clip(RoundedCornerShape(22.dp))
            .then(
                if (highlight) {
                    Modifier.border(2.dp, CanaryYellow, RoundedCornerShape(22.dp))
                } else {
                    Modifier.border(1.dp, MaterialTheme.colorScheme.outline.copy(alpha = 0.4f), RoundedCornerShape(22.dp))
                }
            )
            .clickable { onClick() }
            .testTag(testTag),
        shape = RoundedCornerShape(22.dp),
        color = MaterialTheme.colorScheme.surface,
        shadowElevation = 2.dp,
    ) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(16.dp),
            verticalArrangement = Arrangement.SpaceBetween,
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Icon(
                    imageVector = icon,
                    contentDescription = null,
                    tint = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.size(18.dp),
                )
                Column(modifier = Modifier.weight(1f)) {
                    Text(
                        text = title,
                        style = MaterialTheme.typography.titleSmall,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                    Text(
                        text = subtitle,
                        style = MaterialTheme.typography.labelSmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.Bottom,
            ) {
                Row(verticalAlignment = Alignment.Bottom) {
                    Text(
                        text = value,
                        style = MaterialTheme.typography.headlineMedium.copy(
                            fontFamily = JetBrainsMonoFontFamily,
                            fontWeight = FontWeight.Bold,
                        ),
                    )
                    Spacer(modifier = Modifier.width(4.dp))
                    Text(
                        text = unit,
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(bottom = 3.dp),
                    )
                }

                Box(
                    modifier = Modifier
                        .size(28.dp)
                        .clip(CircleShape)
                        .background(if (highlight) CanaryYellow else Color.Transparent),
                    contentAlignment = Alignment.Center,
                ) {
                    Icon(
                        imageVector = Icons.Filled.ArrowOutward,
                        contentDescription = null,
                        tint = if (highlight) Color(0xFF0A0A0A) else MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.size(16.dp),
                    )
                }
            }
        }
    }
}

@Composable
fun BatchTrendCard(
    todayTotal: Int,
    dailyTrend: List<DailyTrendItem>,
    onOpenBatches: () -> Unit,
) {
    val maxVal = max(1, dailyTrend.maxOfOrNull { it.total } ?: 1)

    Surface(
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surface,
        shadowElevation = 2.dp,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column(
            modifier = Modifier.padding(18.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Icon(
                        imageVector = Icons.AutoMirrored.Filled.TrendingUp,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.size(18.dp),
                    )
                    Text("Tren Harian Prosotan", style = MaterialTheme.typography.titleMedium)
                }
                IconButton(
                    onClick = onOpenBatches,
                    modifier = Modifier.testTag("trend_open_batches_button"),
                ) {
                    Icon(Icons.Filled.ArrowOutward, contentDescription = "Lihat semua sesi", modifier = Modifier.size(18.dp))
                }
            }

            Row(verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(
                    text = todayTotal.toString(),
                    style = MaterialTheme.typography.displaySmall.copy(fontFamily = JetBrainsMonoFontFamily),
                )
                Text(
                    text = "ekor terhitung hari ini",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(bottom = 4.dp),
                )
            }

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(130.dp),
                horizontalArrangement = Arrangement.SpaceEvenly,
                verticalAlignment = Alignment.Bottom,
            ) {
                dailyTrend.forEachIndexed { idx, day ->
                    val hasData = day.total > 0 || day.samples > 0
                    val isToday = idx == dailyTrend.lastIndex
                    val pct = if (hasData) {
                        max(16, ((day.total.toDouble() / maxVal) * 100.0).roundToInt())
                    } else {
                        28 + ((idx * 13) % 38)
                    }
                    val barColor = when {
                        hasData && isToday -> CanaryAmber
                        hasData -> CanaryGoldDark
                        else -> MaterialTheme.colorScheme.outline
                    }

                    Column(
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.Bottom,
                        modifier = Modifier
                            .weight(1f)
                            .fillMaxHeight(),
                    ) {
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .fillMaxWidth(),
                            contentAlignment = Alignment.BottomCenter,
                        ) {
                            Box(
                                modifier = Modifier
                                    .width(14.dp)
                                    .fillMaxHeight(pct / 100f)
                                    .clip(CircleShape)
                                    .background(barColor)
                            )
                        }
                        Spacer(modifier = Modifier.height(6.dp))
                        Text(
                            text = day.label.substringBefore(" "),
                            style = MaterialTheme.typography.labelSmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                }
            }
        }
    }
}

@Composable
fun TodayThroughputCard(
    todayTotal: Int,
    batchesCount: Int,
    recentSnapshots: List<DetectionSnapshot>,
    onOpenLogs: () -> Unit,
) {
    val slots = 14
    val recent = recentSnapshots.takeLast(slots)
    val maxTotal = max(1, recent.maxOfOrNull { it.totalCount } ?: 1)

    Surface(
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surface,
        shadowElevation = 2.dp,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column(
            modifier = Modifier.padding(18.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Icon(
                        imageVector = Icons.Filled.BarChart,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.size(18.dp),
                    )
                    Text("Volume Deteksi", style = MaterialTheme.typography.titleMedium)
                }
                IconButton(
                    onClick = onOpenLogs,
                    modifier = Modifier.testTag("throughput_open_logs_button"),
                ) {
                    Icon(Icons.Filled.ArrowOutward, contentDescription = "Buka riwayat deteksi", modifier = Modifier.size(18.dp))
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.Bottom,
            ) {
                Row(verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    Text(
                        text = todayTotal.toString(),
                        style = MaterialTheme.typography.headlineMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                    )
                    Text(
                        text = "DOC",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(bottom = 3.dp),
                    )
                }
                Text(
                    text = "Sesi: $batchesCount",
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(68.dp),
                horizontalArrangement = Arrangement.spacedBy(5.dp),
                verticalAlignment = Alignment.Bottom,
            ) {
                val offset = slots - recent.size
                for (idx in 0 until slots) {
                    val snap = if (idx >= offset) recent[idx - offset] else null
                    val pct = if (snap != null) {
                        max(18, ((snap.totalCount.toDouble() / maxTotal) * 100.0).roundToInt())
                    } else 100
                    Box(
                        modifier = Modifier
                            .weight(1f)
                            .fillMaxHeight(pct / 100f)
                            .clip(CircleShape)
                            .background(if (snap != null) CanaryAmber else MaterialTheme.colorScheme.outline)
                    )
                }
            }
        }
    }
}

@Composable
fun InferencePerformanceCard(
    latestMs: Double,
    latestFps: Double,
    latestConf: Double,
    recentSnapshots: List<DetectionSnapshot>,
    onOpenThresholds: () -> Unit,
) {
    val slots = 7
    val recent = recentSnapshots.takeLast(slots)
    val maxMs = max(50.0, recent.filter { it.inferenceMs.isFinite() }.maxOfOrNull { it.inferenceMs } ?: 50.0)

    Surface(
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surface,
        shadowElevation = 2.dp,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column(
            modifier = Modifier.padding(18.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Icon(
                        imageVector = Icons.Filled.Memory,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.size(18.dp),
                    )
                    Text("Kecepatan Kamera", style = MaterialTheme.typography.titleMedium)
                }
                IconButton(
                    onClick = onOpenThresholds,
                    modifier = Modifier.testTag("perf_open_thresholds_button"),
                ) {
                    Icon(Icons.Filled.ArrowOutward, contentDescription = "Pengaturan Hitungan", modifier = Modifier.size(18.dp))
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.Bottom,
            ) {
                Row(verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    Text(
                        text = if (latestMs.isFinite() && latestMs > 0.0) String.format(Locale.US, "%.1f", latestMs) else "0",
                        style = MaterialTheme.typography.headlineMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                    )
                    Text(
                        text = "ms",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.padding(bottom = 3.dp),
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    Text(
                        text = "FPS: ${if (latestFps.isFinite() && latestFps > 0.0) String.format(Locale.US, "%.1f", latestFps) else "0"}",
                        style = MaterialTheme.typography.labelSmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Text(
                        text = "Akurasi: ${if (latestConf.isFinite() && latestConf > 0.0) "${latestConf.roundToInt()}%" else "—"}",
                        style = MaterialTheme.typography.labelSmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
            }

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(82.dp),
                horizontalArrangement = Arrangement.SpaceEvenly,
                verticalAlignment = Alignment.Bottom,
            ) {
                val offset = slots - recent.size
                for (idx in 0 until slots) {
                    val snap = if (idx >= offset) recent[idx - offset] else null
                    val label = snap?.let { DateTimeCompat.formatLocalTimeHHmm(it.recordedAt) } ?: "--:--"

                    val safeMs = snap?.inferenceMs?.takeIf { it.isFinite() } ?: 0.0
                    val safeConf = snap?.avgConfidence?.takeIf { it.isFinite() } ?: 0.0
                    val safeFps = snap?.fps?.takeIf { it.isFinite() } ?: 0.0

                    val h1 = if (snap != null) min(100, max(20, ((safeMs / maxMs) * 100.0).roundToInt())) else 28
                    val h2 = if (snap != null) min(100, max(20, safeConf.roundToInt())) else 45
                    val h3 = if (snap != null) max(18, min(100, (safeFps * 3.0).roundToInt())) else 32
                    val highLat = snap != null && safeMs > 120.0

                    Column(
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.Bottom,
                        modifier = Modifier
                            .weight(1f)
                            .fillMaxHeight(),
                    ) {
                        Row(
                            modifier = Modifier.weight(1f),
                            horizontalArrangement = Arrangement.spacedBy(2.dp),
                            verticalAlignment = Alignment.Bottom,
                        ) {
                            Box(
                                modifier = Modifier
                                    .width(5.dp)
                                    .fillMaxHeight(h1 / 100f)
                                    .clip(CircleShape)
                                    .background(
                                        when {
                                            snap == null -> MaterialTheme.colorScheme.outline
                                            highLat -> AlertWarningAmber
                                            else -> CanaryAmber
                                        }
                                    )
                            )
                            Box(
                                modifier = Modifier
                                    .width(5.dp)
                                    .fillMaxHeight(h2 / 100f)
                                    .clip(CircleShape)
                                    .background(if (snap != null) CanaryGoldDark else MaterialTheme.colorScheme.outline)
                            )
                            Box(
                                modifier = Modifier
                                    .width(5.dp)
                                    .fillMaxHeight(h3 / 100f)
                                    .clip(CircleShape)
                                    .background(if (snap != null) CanaryYellow else MaterialTheme.colorScheme.outline)
                            )
                        }
                        Spacer(modifier = Modifier.height(4.dp))
                        Text(
                            text = if (idx % 2 == 0) label else "",
                            style = MaterialTheme.typography.labelSmall.copy(fontSize = 9.sp),
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                }
            }
        }
    }
}

@Composable
fun ConfidenceTimelineCard(
    latestConf: Double,
    recentSnapshots: List<DetectionSnapshot>,
    onOpenLogs: () -> Unit,
) {
    val points = recentSnapshots.takeLast(16)
    val latestTime = points.lastOrNull()?.let {
        DateTimeCompat.formatLocalTimeHHmm(it.recordedAt).takeIf { label -> label != "--:--" }
    }
    val emptyStroke = MaterialTheme.colorScheme.outline

    Surface(
        shape = RoundedCornerShape(24.dp),
        color = MaterialTheme.colorScheme.surface,
        shadowElevation = 2.dp,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column(
            modifier = Modifier.padding(18.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Icon(
                        imageVector = Icons.AutoMirrored.Filled.ShowChart,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.onSurfaceVariant,
                        modifier = Modifier.size(18.dp),
                    )
                    Text("Akurasi Hitungan", style = MaterialTheme.typography.titleMedium)
                }
                IconButton(
                    onClick = onOpenLogs,
                    modifier = Modifier.testTag("conf_open_logs_button"),
                ) {
                    Icon(Icons.Filled.ArrowOutward, contentDescription = "Riwayat akurasi", modifier = Modifier.size(18.dp))
                }
            }

            Row(verticalAlignment = Alignment.Bottom, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(
                    text = if (latestConf.isFinite() && latestConf > 0.0) String.format(Locale.US, "%.1f", latestConf) else "0.0",
                    style = MaterialTheme.typography.headlineMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                )
                Text(
                    text = "%",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    modifier = Modifier.padding(bottom = 3.dp),
                )
            }

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(88.dp),
                verticalAlignment = Alignment.Bottom,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Column(
                    modifier = Modifier.fillMaxHeight(),
                    verticalArrangement = Arrangement.SpaceBetween,
                ) {
                    Text("100", style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    Text("50", style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                    Text("0", style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                }

                Box(
                    modifier = Modifier
                        .weight(1f)
                        .fillMaxHeight(),
                ) {
                    Canvas(modifier = Modifier.fillMaxSize()) {
                        val w = size.width
                        val h = size.height
                        if (points.isEmpty()) {
                            drawLine(
                                color = emptyStroke,
                                start = Offset(0f, h - 6f),
                                end = Offset(w, h - 6f),
                                strokeWidth = 4f,
                            )
                        } else {
                            val coords = points.mapIndexed { idx, p ->
                                val x = if (points.size == 1) w / 2f else (idx.toFloat() / (points.size - 1)) * w
                                val clamped = p.avgConfidence.coerceIn(0.0, 100.0).toFloat()
                                val y = h - (clamped / 100f) * (h - 14f) - 6f
                                Offset(x, y)
                            }
                            val linePath = Path().apply {
                                if (coords.size == 1) {
                                    moveTo(0f, coords[0].y)
                                    lineTo(w, coords[0].y)
                                } else {
                                    moveTo(coords.first().x, coords.first().y)
                                    for (i in 1 until coords.size) {
                                        lineTo(coords[i].x, coords[i].y)
                                    }
                                }
                            }
                            val areaPath = Path().apply {
                                addPath(linePath)
                                val lastX = if (coords.size == 1) w else coords.last().x
                                val firstX = if (coords.size == 1) 0f else coords.first().x
                                lineTo(lastX, h)
                                lineTo(firstX, h)
                                close()
                            }
                            drawPath(
                                path = areaPath,
                                brush = Brush.verticalGradient(
                                    colors = listOf(
                                        CanaryAmber.copy(alpha = 0.34f),
                                        CanaryAmber.copy(alpha = 0.02f),
                                    )
                                ),
                            )
                            drawPath(
                                path = linePath,
                                color = CanaryGoldDark,
                                style = Stroke(width = 5f, cap = StrokeCap.Round, join = StrokeJoin.Round),
                            )
                        }
                    }

                    if (latestTime != null) {
                        Surface(
                            shape = CircleShape,
                            color = Color(0xFFFDE047),
                            modifier = Modifier.align(Alignment.TopEnd),
                        ) {
                            Text(
                                text = latestTime,
                                style = MaterialTheme.typography.labelSmall,
                                fontWeight = FontWeight.Bold,
                                color = Color(0xFF0A0A0A),
                                modifier = Modifier.padding(horizontal = 8.dp, vertical = 2.dp),
                            )
                        }
                    }
                }
            }
        }
    }
}
