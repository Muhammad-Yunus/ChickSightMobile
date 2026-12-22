package com.example.data

import com.example.model.MqttConnectionStatus
import com.example.util.ChickSightLogger
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.ByteArrayOutputStream
import java.io.EOFException
import java.io.IOException
import java.net.ConnectException
import java.net.InetSocketAddress
import java.net.NoRouteToHostException
import java.net.Socket
import java.net.SocketException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.util.UUID
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import kotlin.random.Random

/**
 * High-performance, fault-tolerant MQTT v3.1.1 TCP client tailored for SSCMA bounding box streams.
 *
 * Key resilience features:
 * - Decoupled reader thread + bounded DROP_OLDEST dispatch channel so JSON parsing never stalls TCP/PING.
 * - Independent RX/TX/PING timeout tracking to reliably detect half-open Wi-Fi sockets.
 * - Full QoS 0/1/2 handshake safety (PUBACK, PUBREC/PUBCOMP) and strict packet validation.
 * - Host/topic sanitization, jittered exponential reconnect backoff, and comprehensive structured logging.
 */
class MqttClientEngine {
    private val lock = Any()
    private val generation = AtomicLong(0L)
    private val packetIdSeq = AtomicInteger(1)
    private val totalMessages = AtomicLong(0L)
    private val droppedMessages = AtomicLong(0L)
    private val reconnectCount = AtomicInteger(0)

    private var readerJob: Job? = null
    private var consumerJob: Job? = null
    private var activeSocket: Socket? = null
    private var dispatchChannel: Channel<IncomingMessage>? = null

    @Volatile
    var lastRxEpochMs: Long = 0L
        private set

    private data class IncomingMessage(
        val topic: String,
        val payload: String,
        val receivedEpochMs: Long,
        val isRetained: Boolean,
    )

    data class Counters(
        val totalMessages: Long,
        val droppedMessages: Long,
        val reconnectCount: Int,
        val lastRxEpochMs: Long,
    )

    fun snapshotCounters(): Counters = Counters(
        totalMessages = totalMessages.get(),
        droppedMessages = droppedMessages.get(),
        reconnectCount = reconnectCount.get(),
        lastRxEpochMs = lastRxEpochMs,
    )

    fun start(
        scope: CoroutineScope,
        host: String,
        port: Int,
        topic: String,
        username: String = "",
        password: String = "",
        keepAliveSec: Int = 15,
        onStatus: (
            status: MqttConnectionStatus,
            errorMessage: String?,
            isConnectionRefused: Boolean,
            reconnectCount: Int,
        ) -> Unit,
        onMessage: (topic: String, payload: String, receivedEpochMs: Long, isRetained: Boolean) -> Unit,
    ) {
        val (cleanHost, parsedPort) = sanitizeHostAndPort(host, port)
        val cleanTopic = topic.trim().trim('"', '\'')
        val safeKeepAlive = keepAliveSec.coerceIn(5, 120)
        val gen: Long
        synchronized(lock) {
            gen = generation.incrementAndGet()
            readerJob?.cancel()
            readerJob = null
            consumerJob?.cancel()
            consumerJob = null
            dispatchChannel?.close()
            dispatchChannel = null
            closeSocketLocked()
        }

        totalMessages.set(0L)
        droppedMessages.set(0L)
        reconnectCount.set(0)
        lastRxEpochMs = 0L

        if (cleanHost.isEmpty() || cleanTopic.isEmpty()) {
            ChickSightLogger.i(ChickSightLogger.TAG_MQTT, "Disabled (host or topic empty)")
            onStatus(MqttConnectionStatus.DISCONNECTED, null, false, 0)
            return
        }

        if (hasInvalidTopicFilter(cleanTopic)) {
            val msg = "Format topik MQTT tidak valid"
            ChickSightLogger.e(ChickSightLogger.TAG_MQTT, "$msg: '$cleanTopic'")
            onStatus(MqttConnectionStatus.ERROR, msg, false, 0)
            return
        }

        // Bounded queue: keep freshest frames only when consumer falls behind
        val channel = Channel<IncomingMessage>(
            capacity = DISPATCH_QUEUE_CAPACITY,
            onBufferOverflow = BufferOverflow.DROP_OLDEST,
            onUndeliveredElement = {
                droppedMessages.incrementAndGet()
            },
        )

        val consumer = scope.launch(Dispatchers.Default) {
            try {
                for (msg in channel) {
                    if (!isActive || generation.get() != gen) break
                    try {
                        onMessage(msg.topic, msg.payload, msg.receivedEpochMs, msg.isRetained)
                    } catch (e: Exception) {
                        ChickSightLogger.w(ChickSightLogger.TAG_MQTT, "Consumer callback error", e)
                    }
                }
            } finally {
                ChickSightLogger.d(ChickSightLogger.TAG_MQTT, "Consumer loop stopped (gen=$gen)")
            }
        }

        val reader = scope.launch(Dispatchers.IO) {
            var backoffMs = BASE_BACKOFF_MS
            var attempt = 0

            while (isActive && generation.get() == gen) {
                var socket: Socket? = null
                var connectedAtMs = 0L
                val isRetry = attempt > 0
                attempt++

                try {
                    if (isRetry) {
                        val rc = reconnectCount.incrementAndGet()
                        ChickSightLogger.i(
                            ChickSightLogger.TAG_MQTT,
                            "Reconnecting #$rc to $cleanHost:$parsedPort topic='$cleanTopic'",
                        )
                    } else {
                        ChickSightLogger.i(
                            ChickSightLogger.TAG_MQTT,
                            "Connecting to $cleanHost:$parsedPort topic='$cleanTopic' keepAlive=${safeKeepAlive}s",
                        )
                    }

                    onStatus(MqttConnectionStatus.CONNECTING, null, false, reconnectCount.get())

                    socket = Socket()
                    synchronized(lock) {
                        if (generation.get() != gen) {
                            runCatching { socket.close() }
                            return@launch
                        }
                        activeSocket = socket
                    }

                    socket.tcpNoDelay = true
                    socket.keepAlive = true
                    socket.receiveBufferSize = 64 * 1024
                    socket.connect(InetSocketAddress(cleanHost, parsedPort), CONNECT_TIMEOUT_MS)
                    socket.soTimeout = SOCKET_READ_TIMEOUT_MS

                    val input = BufferedInputStream(socket.getInputStream(), 16 * 1024)
                    val output = BufferedOutputStream(socket.getOutputStream(), 4096)

                    // Compact client ID (11 chars) compatible with all MQTT v3.1.1 brokers
                    val clientId = "cs-${UUID.randomUUID().toString().replace("-", "").take(8)}"
                    sendConnect(output, clientId, username.trim(), password, safeKeepAlive)

                    val connAck = readPacketWithDeadline(input, CONNECT_TIMEOUT_MS.toLong())
                    if ((connAck.fixedHeader and 0xF0) != TYPE_CONNACK || connAck.payload.size < 2) {
                        throw IOException("Respons CONNACK broker tidak valid (hdr=0x${connAck.fixedHeader.toString(16)})")
                    }
                    val returnCode = connAck.payload[1].toInt() and 0xFF
                    if (returnCode != 0) {
                        val reason = when (returnCode) {
                            1 -> "Versi protokol MQTT ditolak"
                            2 -> "Client ID ditolak"
                            3 -> "Broker MQTT tidak tersedia"
                            4 -> "Username atau password MQTT salah"
                            5 -> "Akses MQTT tidak diizinkan"
                            else -> "CONNACK error ($returnCode)"
                        }
                        throw IOException(reason)
                    }

                    val subPacketId = nextPacketId()
                    sendSubscribe(output, subPacketId, cleanTopic, qos = 0)
                    connectedAtMs = System.currentTimeMillis()
                    var lastRxMs = connectedAtMs
                    var lastTxMs = connectedAtMs
                    var pingSentAtMs = 0L
                    var awaitingPingResp = false
                    var subAcked = false

                    ChickSightLogger.i(
                        ChickSightLogger.TAG_MQTT,
                        "Connected (clientId=$clientId), subscribed '$cleanTopic'",
                    )
                    onStatus(MqttConnectionStatus.CONNECTED, null, false, reconnectCount.get())

                    val pingIntervalMs = (safeKeepAlive * 1000L * 2L) / 3L
                    val pingTimeoutMs = (safeKeepAlive * 1500L).coerceAtLeast(8_000L)

                    while (isActive && generation.get() == gen) {
                        val now = System.currentTimeMillis()

                        // Detect half-open TCP connection independently from TX timestamps
                        if (awaitingPingResp && (now - pingSentAtMs) >= pingTimeoutMs) {
                            throw SocketTimeoutException("PINGRESP timeout (${now - pingSentAtMs}ms)")
                        }

                        if (!awaitingPingResp && ((now - lastRxMs) >= pingIntervalMs || (now - lastTxMs) >= pingIntervalMs)) {
                            sendPingReq(output)
                            pingSentAtMs = now
                            lastTxMs = now
                            awaitingPingResp = true
                            ChickSightLogger.d(ChickSightLogger.TAG_MQTT, "PINGREQ sent")
                        }

                        val packet = try {
                            readPacket(input)
                        } catch (_: SocketTimeoutException) {
                            continue
                        }

                        val rxNow = System.currentTimeMillis()
                        lastRxMs = rxNow
                        val type = packet.fixedHeader and 0xF0
                        val flags = packet.fixedHeader and 0x0F

                        when (type) {
                            TYPE_PUBLISH -> {
                                val qos = (flags shr 1) and 0x03
                                val retain = (flags and 0x01) != 0
                                val parsed = parsePublishPayload(packet.payload, qos)
                                if (parsed == null) {
                                    ChickSightLogger.w(
                                        ChickSightLogger.TAG_MQTT,
                                        "Malformed PUBLISH dropped (len=${packet.payload.size}, qos=$qos)",
                                    )
                                    continue
                                }

                                // Handle QoS ack handshake safely even though we subscribe QoS 0
                                when (qos) {
                                    1 -> parsed.packetId?.let {
                                        sendSimplePacketId(output, TYPE_PUBACK, 0x00, it)
                                        lastTxMs = System.currentTimeMillis()
                                    }
                                    2 -> parsed.packetId?.let {
                                        sendSimplePacketId(output, TYPE_PUBREC, 0x00, it)
                                        lastTxMs = System.currentTimeMillis()
                                    }
                                }

                                if (parsed.message.isBlank()) {
                                    ChickSightLogger.d(ChickSightLogger.TAG_MQTT, "Empty payload ignored on '${parsed.topic}'")
                                    continue
                                }

                                lastRxEpochMs = rxNow
                                totalMessages.incrementAndGet()
                                val msgObj = IncomingMessage(
                                    topic = parsed.topic,
                                    payload = parsed.message,
                                    receivedEpochMs = rxNow,
                                    isRetained = retain,
                                )
                                val result = channel.trySend(msgObj)
                                if (result.isFailure) {
                                    droppedMessages.incrementAndGet()
                                }
                            }
                            TYPE_PUBREL -> {
                                if (packet.payload.size >= 2) {
                                    val pid = ((packet.payload[0].toInt() and 0xFF) shl 8) or (packet.payload[1].toInt() and 0xFF)
                                    sendSimplePacketId(output, TYPE_PUBCOMP, 0x00, pid)
                                    lastTxMs = System.currentTimeMillis()
                                }
                            }
                            TYPE_PINGRESP -> {
                                awaitingPingResp = false
                                val rtt = if (pingSentAtMs > 0L) rxNow - pingSentAtMs else -1L
                                ChickSightLogger.d(ChickSightLogger.TAG_MQTT, "PINGRESP ok (rtt=${rtt}ms)")
                            }
                            TYPE_SUBACK -> {
                                if (packet.payload.size >= 3) {
                                    val grantedQos = packet.payload[2].toInt() and 0xFF
                                    if (grantedQos == 0x80) {
                                        throw IOException("Subscribe topik MQTT ditolak broker")
                                    }
                                    subAcked = true
                                    ChickSightLogger.i(ChickSightLogger.TAG_MQTT, "SUBACK ok (grantedQoS=$grantedQos)")
                                }
                            }
                            TYPE_DISCONNECT -> {
                                throw EOFException("Broker mengirim DISCONNECT")
                            }
                            else -> {
                                if (subAcked) {
                                    ChickSightLogger.d(
                                        ChickSightLogger.TAG_MQTT,
                                        "Unhandled packet type=0x${type.toString(16)} len=${packet.payload.size}",
                                    )
                                }
                            }
                        }
                    }
                } catch (e: ConnectException) {
                    if (generation.get() == gen) {
                        val msg = "Koneksi MQTT ditolak ($cleanHost:$parsedPort)"
                        ChickSightLogger.w(ChickSightLogger.TAG_MQTT, msg, e)
                        onStatus(MqttConnectionStatus.ERROR, msg, true, reconnectCount.get())
                    }
                } catch (e: UnknownHostException) {
                    if (generation.get() == gen) {
                        val msg = "Host MQTT tidak ditemukan ($cleanHost)"
                        ChickSightLogger.w(ChickSightLogger.TAG_MQTT, msg, e)
                        onStatus(MqttConnectionStatus.ERROR, msg, false, reconnectCount.get())
                    }
                } catch (e: NoRouteToHostException) {
                    if (generation.get() == gen) {
                        val msg = "Tidak ada rute ke broker ($cleanHost:$parsedPort)"
                        ChickSightLogger.w(ChickSightLogger.TAG_MQTT, msg, e)
                        onStatus(MqttConnectionStatus.ERROR, msg, false, reconnectCount.get())
                    }
                } catch (e: EOFException) {
                    if (generation.get() == gen) {
                        val msg = e.message?.ifBlank { null } ?: "Koneksi MQTT diputus broker"
                        ChickSightLogger.w(ChickSightLogger.TAG_MQTT, msg)
                        onStatus(MqttConnectionStatus.ERROR, msg, false, reconnectCount.get())
                    }
                } catch (e: SocketException) {
                    if (isActive && generation.get() == gen) {
                        val msg = e.message?.take(120) ?: "Koneksi socket MQTT terputus"
                        val refused = msg.contains("ECONNREFUSED", ignoreCase = true) ||
                            msg.contains("Connection refused", ignoreCase = true)
                        ChickSightLogger.w(ChickSightLogger.TAG_MQTT, msg, e)
                        onStatus(MqttConnectionStatus.ERROR, msg, refused, reconnectCount.get())
                    }
                } catch (e: Exception) {
                    if (isActive && generation.get() == gen) {
                        val msg = e.message?.take(120) ?: "Gagal terhubung ke broker MQTT"
                        val refused = msg.contains("ECONNREFUSED", ignoreCase = true) ||
                            msg.contains("Connection refused", ignoreCase = true)
                        ChickSightLogger.w(ChickSightLogger.TAG_MQTT, msg, e)
                        onStatus(MqttConnectionStatus.ERROR, msg, refused, reconnectCount.get())
                    }
                } finally {
                    synchronized(lock) {
                        if (activeSocket === socket) activeSocket = null
                    }
                    runCatching { socket?.close() }
                }

                if (isActive && generation.get() == gen) {
                    // Reset backoff only after a sustained healthy session
                    val sessionDurationMs = if (connectedAtMs > 0L) System.currentTimeMillis() - connectedAtMs else 0L
                    backoffMs = if (sessionDurationMs >= HEALTHY_SESSION_MS) {
                        BASE_BACKOFF_MS
                    } else {
                        (backoffMs * 2L).coerceAtMost(MAX_BACKOFF_MS)
                    }
                    val jitter = Random.nextLong(-backoffMs / 5L, (backoffMs / 5L) + 1L)
                    val waitMs = (backoffMs + jitter).coerceIn(1000L, MAX_BACKOFF_MS)
                    ChickSightLogger.d(ChickSightLogger.TAG_MQTT, "Retry backoff ${waitMs}ms (prevSession=${sessionDurationMs}ms)")
                    delay(waitMs)
                }
            }
        }

        synchronized(lock) {
            if (generation.get() == gen) {
                dispatchChannel = channel
                consumerJob = consumer
                readerJob = reader
            } else {
                channel.close()
                consumer.cancel()
                reader.cancel()
            }
        }
    }

    fun stop() = synchronized(lock) {
        val prev = generation.incrementAndGet()
        readerJob?.cancel()
        readerJob = null
        consumerJob?.cancel()
        consumerJob = null
        dispatchChannel?.close()
        dispatchChannel = null
        closeSocketLocked()
        ChickSightLogger.d(ChickSightLogger.TAG_MQTT, "Stopped (newGen=$prev)")
    }

    private fun closeSocketLocked() {
        val s = activeSocket ?: return
        activeSocket = null
        runCatching { s.close() }
    }

    private fun nextPacketId(): Int {
        val id = packetIdSeq.getAndIncrement() and 0xFFFF
        return if (id == 0) 1 else id
    }

    private fun sanitizeHostAndPort(rawHost: String, fallbackPort: Int): Pair<String, Int> {
        var cleaned = rawHost.trim()
            .removePrefix("mqtt://")
            .removePrefix("tcp://")
            .removePrefix("ws://")
            .removePrefix("wss://")
            .substringBefore("/")
            .trim()
        var resolvedPort = fallbackPort.coerceIn(1, 65535)
        if (cleaned.contains(":") && !cleaned.startsWith("[")) {
            val hostPart = cleaned.substringBeforeLast(":").trim()
            val portPart = cleaned.substringAfterLast(":").trim().toIntOrNull()
            if (hostPart.isNotEmpty()) cleaned = hostPart
            if (portPart != null && portPart in 1..65535) resolvedPort = portPart
        }
        return cleaned to resolvedPort
    }

    private fun hasInvalidTopicFilter(topic: String): Boolean {
        if (topic.isEmpty() || topic.contains('\u0000')) return true
        val hashIdx = topic.indexOf('#')
        if (hashIdx >= 0 && hashIdx != topic.lastIndex) return true
        if (hashIdx > 0 && topic[hashIdx - 1] != '/') return true
        return false
    }

    private data class RawPacket(val fixedHeader: Int, val payload: ByteArray)
    private data class ParsedPublish(val topic: String, val message: String, val packetId: Int?)

    private fun writeUtf8(out: ByteArrayOutputStream, text: String) {
        val bytes = text.toByteArray(Charsets.UTF_8)
        out.write((bytes.size shr 8) and 0xFF)
        out.write(bytes.size and 0xFF)
        out.write(bytes)
    }

    private fun writeRemainingLength(out: BufferedOutputStream, length: Int) {
        var value = length
        do {
            var encoded = value % 128
            value /= 128
            if (value > 0) encoded = encoded or 0x80
            out.write(encoded)
        } while (value > 0)
    }

    private fun sendConnect(
        out: BufferedOutputStream,
        clientId: String,
        username: String,
        password: String,
        keepAliveSec: Int,
    ) {
        val body = ByteArrayOutputStream(128)
        writeUtf8(body, "MQTT")
        body.write(0x04) // Protocol level 4 = MQTT 3.1.1

        var flags = 0x02 // Clean Session
        if (username.isNotBlank()) {
            flags = flags or 0x80
            if (password.isNotEmpty()) flags = flags or 0x40
        }
        body.write(flags)
        body.write((keepAliveSec shr 8) and 0xFF)
        body.write(keepAliveSec and 0xFF)

        writeUtf8(body, clientId)
        if (username.isNotBlank()) {
            writeUtf8(body, username)
            if (password.isNotEmpty()) writeUtf8(body, password)
        }

        val payload = body.toByteArray()
        out.write(TYPE_CONNECT)
        writeRemainingLength(out, payload.size)
        out.write(payload)
        out.flush()
    }

    private fun sendSubscribe(out: BufferedOutputStream, packetId: Int, topic: String, qos: Int) {
        val body = ByteArrayOutputStream(topic.length + 8)
        body.write((packetId shr 8) and 0xFF)
        body.write(packetId and 0xFF)
        writeUtf8(body, topic)
        body.write(qos and 0x03)

        val payload = body.toByteArray()
        out.write(TYPE_SUBSCRIBE or 0x02) // Required flags 0b0010 for SUBSCRIBE
        writeRemainingLength(out, payload.size)
        out.write(payload)
        out.flush()
    }

    private fun sendSimplePacketId(out: BufferedOutputStream, type: Int, flags: Int, packetId: Int) {
        out.write(type or (flags and 0x0F))
        out.write(0x02)
        out.write((packetId shr 8) and 0xFF)
        out.write(packetId and 0xFF)
        out.flush()
    }

    private fun sendPingReq(out: BufferedOutputStream) {
        out.write(TYPE_PINGREQ)
        out.write(0x00)
        out.flush()
    }

    private fun readPacketWithDeadline(input: BufferedInputStream, deadlineMs: Long): RawPacket {
        val end = System.currentTimeMillis() + deadlineMs
        while (true) {
            try {
                return readPacket(input)
            } catch (e: SocketTimeoutException) {
                if (System.currentTimeMillis() >= end) throw e
            }
        }
    }

    private fun readPacket(input: BufferedInputStream): RawPacket {
        val header = input.read()
        if (header < 0) throw EOFException("Stream MQTT ditutup")

        var multiplier = 1
        var remaining = 0
        var bytesRead = 0
        var digit: Int
        do {
            digit = input.read()
            if (digit < 0) throw EOFException("Header panjang MQTT terpotong")
            bytesRead++
            if (bytesRead > 4) {
                throw IOException("Remaining Length MQTT melebihi 4 byte")
            }
            remaining += (digit and 0x7F) * multiplier
            multiplier *= 128
        } while ((digit and 0x80) != 0)

        if (remaining < 0 || remaining > MAX_PACKET_BYTES) {
            throw IOException("Ukuran paket MQTT tidak valid ($remaining byte)")
        }

        val payload = ByteArray(remaining)
        var readTotal = 0
        while (readTotal < remaining) {
            val n = input.read(payload, readTotal, remaining - readTotal)
            if (n < 0) throw EOFException("Payload MQTT terpotong ($readTotal/$remaining)")
            readTotal += n
        }
        return RawPacket(header, payload)
    }

    private fun parsePublishPayload(payload: ByteArray, qos: Int): ParsedPublish? {
        if (payload.size < 2) return null
        val topicLen = ((payload[0].toInt() and 0xFF) shl 8) or (payload[1].toInt() and 0xFF)
        var idx = 2
        if (topicLen <= 0 || idx + topicLen > payload.size) return null
        val topic = try {
            String(payload, idx, topicLen, Charsets.UTF_8)
        } catch (_: Exception) {
            return null
        }
        idx += topicLen

        var packetId: Int? = null
        if (qos > 0) {
            if (idx + 2 > payload.size) return null
            packetId = ((payload[idx].toInt() and 0xFF) shl 8) or (payload[idx + 1].toInt() and 0xFF)
            idx += 2
        }

        val msgLen = payload.size - idx
        if (msgLen < 0) return null
        val message = try {
            String(payload, idx, msgLen, Charsets.UTF_8)
        } catch (_: Exception) {
            return null
        }
        return ParsedPublish(topic = topic, message = message, packetId = packetId)
    }

    companion object {
        private const val TYPE_CONNECT = 0x10
        private const val TYPE_CONNACK = 0x20
        private const val TYPE_PUBLISH = 0x30
        private const val TYPE_PUBACK = 0x40
        private const val TYPE_PUBREC = 0x50
        private const val TYPE_PUBREL = 0x60
        private const val TYPE_PUBCOMP = 0x70
        private const val TYPE_SUBSCRIBE = 0x80
        private const val TYPE_SUBACK = 0x90
        private const val TYPE_PINGREQ = 0xC0
        private const val TYPE_PINGRESP = 0xD0
        private const val TYPE_DISCONNECT = 0xE0

        private const val CONNECT_TIMEOUT_MS = 4_000
        private const val SOCKET_READ_TIMEOUT_MS = 1_000
        private const val BASE_BACKOFF_MS = 1_500L
        private const val MAX_BACKOFF_MS = 10_000L
        private const val HEALTHY_SESSION_MS = 5_000L
        private const val DISPATCH_QUEUE_CAPACITY = 4
        private const val MAX_PACKET_BYTES = 2 * 1024 * 1024
    }
}
