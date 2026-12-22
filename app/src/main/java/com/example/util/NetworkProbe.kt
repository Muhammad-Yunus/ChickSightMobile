package com.example.util

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.net.ConnectException
import java.net.InetSocketAddress
import java.net.NoRouteToHostException
import java.net.Socket
import java.net.SocketTimeoutException
import java.net.URI
import java.net.UnknownHostException

data class TcpProbeResult(
    val label: String,
    val host: String,
    val port: Int,
    val reachable: Boolean,
    val latencyMs: Long,
    val detail: String,
)

/**
 * Lightweight TCP connectivity probes for diagnosing RTSP (:554) and MQTT (:1883)
 * reachability directly from the Android device on the local Wi-Fi network.
 */
object NetworkProbe {

    fun parseRtspHostPort(rawUrl: String): Pair<String, Int>? {
        val clean = rawUrl.trim().replace(Regex("\\s+"), "")
        if (clean.isEmpty()) return null
        val normalized = if (clean.contains("://")) clean else "rtsp://$clean"
        return try {
            val uri = URI(normalized)
            val host = uri.host?.takeIf { it.isNotBlank() } ?: return null
            val port = if (uri.port in 1..65535) uri.port else 554
            host to port
        } catch (_: Exception) {
            val noScheme = normalized.substringAfter("://").substringBefore("/")
            val hostPort = noScheme.substringAfter("@")
            val host = hostPort.substringBefore(":").trim()
            if (host.isEmpty()) return null
            val port = hostPort.substringAfter(":", "554").toIntOrNull()?.coerceIn(1, 65535) ?: 554
            host to port
        }
    }

    fun sanitizeMqttHostPort(rawHost: String, fallbackPort: Int): Pair<String, Int> {
        var h = rawHost.trim().trim('"', '\'')
        val schemeIdx = h.indexOf("://")
        if (schemeIdx >= 0) {
            h = h.substring(schemeIdx + 3)
        }
        h = h.substringBefore("/").substringAfter("@").trim()
        var port = fallbackPort.coerceIn(1, 65535)
        if (!h.startsWith("[") && h.count { it == ':' } == 1) {
            val candidate = h.substringAfter(":")
            candidate.toIntOrNull()?.takeIf { it in 1..65535 }?.let {
                port = it
                h = h.substringBefore(":").trim()
            }
        }
        return h to port
    }

    suspend fun probeTcp(
        label: String,
        host: String,
        port: Int,
        timeoutMs: Int = 2_500,
    ): TcpProbeResult = withContext(Dispatchers.IO) {
        val cleanHost = host.trim()
        if (cleanHost.isEmpty()) {
            return@withContext TcpProbeResult(
                label = label,
                host = cleanHost,
                port = port,
                reachable = false,
                latencyMs = -1L,
                detail = "Host kosong",
            )
        }
        val startMs = System.currentTimeMillis()
        try {
            Socket().use { socket ->
                socket.connect(InetSocketAddress(cleanHost, port), timeoutMs)
            }
            val elapsed = (System.currentTimeMillis() - startMs).coerceAtLeast(0L)
            TcpProbeResult(
                label = label,
                host = cleanHost,
                port = port,
                reachable = true,
                latencyMs = elapsed,
                detail = "Terbuka (${elapsed}ms)",
            )
        } catch (_: ConnectException) {
            TcpProbeResult(
                label = label,
                host = cleanHost,
                port = port,
                reachable = false,
                latencyMs = -1L,
                detail = "Ditolak (ECONNREFUSED) — service mati atau bind 127.0.0.1",
            )
        } catch (_: SocketTimeoutException) {
            TcpProbeResult(
                label = label,
                host = cleanHost,
                port = port,
                reachable = false,
                latencyMs = -1L,
                detail = "Timeout (${timeoutMs}ms) — cek IP/firewall/isolasi Wi-Fi",
            )
        } catch (_: NoRouteToHostException) {
            TcpProbeResult(
                label = label,
                host = cleanHost,
                port = port,
                reachable = false,
                latencyMs = -1L,
                detail = "Tidak ada rute — beda subnet atau HP tidak di LAN yang sama",
            )
        } catch (_: UnknownHostException) {
            TcpProbeResult(
                label = label,
                host = cleanHost,
                port = port,
                reachable = false,
                latencyMs = -1L,
                detail = "Host tidak ditemukan",
            )
        } catch (e: Exception) {
            val msg = e.message?.take(80) ?: e::class.java.simpleName
            TcpProbeResult(
                label = label,
                host = cleanHost,
                port = port,
                reachable = false,
                latencyMs = -1L,
                detail = "Gagal: $msg",
            )
        }
    }
}
