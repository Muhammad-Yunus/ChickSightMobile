package com.example.data

import com.example.util.ChickSightLogger
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.ByteArrayOutputStream
import java.io.EOFException
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.URI
import java.util.Collections
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

/**
 * Lightweight local loopback RTSP proxy (`127.0.0.1:0`) that sanitizes malformed SDP
 * lines emitted by embedded cameras (such as reCamera `sscma-node` sending an empty `s=`
 * line, which AndroidX Media3 rejects with `ParserException: Malformed SDP line: s=`).
 *
 * All subsequent RTSP control frames and interleaved RTP/RTCP (`$`) binary packets are
 * streamed directly with `TCP_NODELAY` and 64KB buffers for near-zero latency at 1080p@30fps.
 */
class RtspSdpSanitizingProxy {
    private val lock = Any()
    private val running = AtomicBoolean(false)
    private val connSeq = AtomicInteger(1)
    private val activeSockets = Collections.synchronizedSet(mutableSetOf<Socket>())

    private var serverSocket: ServerSocket? = null
    private var acceptThread: Thread? = null

    @Volatile
    private var upstreamHost: String = ""

    @Volatile
    private var upstreamPort: Int = 554

    @Volatile
    private var localPort: Int = -1

    /**
     * Ensures the loopback proxy is running for the given upstream RTSP URL and returns
     * the rewritten `rtsp://[user:pass@]127.0.0.1:<localPort>/path` URL for ExoPlayer.
     * Returns the original URL unchanged if it uses TLS (`rtsps://`) or cannot be parsed.
     */
    fun prepareUrl(rawUpstreamUrl: String): String {
        val clean = rawUpstreamUrl.trim().replace(Regex("\\s+"), "")
        if (!clean.startsWith("rtsp://", ignoreCase = true)) {
            return clean
        }
        val parsed = parseUpstream(clean) ?: return clean
        val (host, port) = parsed

        val boundPort = synchronized(lock) {
            upstreamHost = host
            upstreamPort = port
            if (running.get() && serverSocket != null && serverSocket?.isClosed == false && localPort > 0) {
                localPort
            } else {
                startLocked()
            }
        }
        if (boundPort <= 0) return clean

        return rewriteToLocal(clean, boundPort)
    }

    fun stop() {
        running.set(false)
        synchronized(lock) {
            runCatching { serverSocket?.close() }
            serverSocket = null
            localPort = -1
        }
        val toClose = synchronized(activeSockets) {
            val copy = activeSockets.toList()
            activeSockets.clear()
            copy
        }
        toClose.forEach { s -> runCatching { s.close() } }
        acceptThread?.interrupt()
        acceptThread = null
    }

    private fun startLocked(): Int {
        runCatching { serverSocket?.close() }
        return try {
            val loopback = InetAddress.getByAddress(byteArrayOf(127, 0, 0, 1))
            val ss = ServerSocket(0, 8, loopback)
            serverSocket = ss
            val port = ss.localPort
            localPort = port
            running.set(true)

            acceptThread = Thread({
                ChickSightLogger.i(
                    ChickSightLogger.TAG_RTSP,
                    "SDP proxy listening on 127.0.0.1:$port -> $upstreamHost:$upstreamPort",
                )
                while (running.get() && !ss.isClosed) {
                    val client = try {
                        ss.accept()
                    } catch (_: IOException) {
                        break
                    }
                    val upHost = upstreamHost
                    val upPort = upstreamPort
                    if (upHost.isEmpty() || !running.get()) {
                        runCatching { client.close() }
                        continue
                    }
                    val cid = connSeq.getAndIncrement()
                    Thread({ handleClient(cid, client, upHost, upPort, port) }, "cs-rtsp-proxy-$cid").apply {
                        isDaemon = true
                        start()
                    }
                }
            }, "cs-rtsp-proxy-accept").apply {
                isDaemon = true
                start()
            }
            port
        } catch (e: IOException) {
            ChickSightLogger.e(ChickSightLogger.TAG_RTSP, "Failed to start local SDP proxy", e)
            -1
        }
    }

    private fun handleClient(
        cid: Int,
        client: Socket,
        upHost: String,
        upPort: Int,
        proxyPort: Int,
    ) {
        var upstream: Socket? = null
        try {
            configureSocket(client)
            upstream = Socket().apply {
                connect(InetSocketAddress(upHost, upPort), 6_000)
                configureSocket(this)
            }
            activeSockets.add(client)
            activeSockets.add(upstream)

            val up = upstream
            val c2u = Thread({
                pumpClientToUpstream(client.getInputStream(), up.getOutputStream(), upHost, upPort, proxyPort)
                runCatching { up.shutdownOutput() }
            }, "cs-rtsp-c2u-$cid").apply {
                isDaemon = true
                start()
            }

            pumpUpstreamToClient(up.getInputStream(), client.getOutputStream(), upHost, upPort, proxyPort)
            runCatching { client.shutdownOutput() }
            runCatching { c2u.join(300L) }
        } catch (e: Exception) {
            ChickSightLogger.d(
                ChickSightLogger.TAG_RTSP,
                "SDP proxy conn #$cid closed: ${e.message ?: e::class.java.simpleName}",
            )
        } finally {
            activeSockets.remove(client)
            runCatching { client.close() }
            if (upstream != null) {
                activeSockets.remove(upstream)
                runCatching { upstream.close() }
            }
        }
    }

    private fun configureSocket(socket: Socket) {
        runCatching { socket.tcpNoDelay = true }
        runCatching { socket.receiveBufferSize = 256 * 1024 }
        runCatching { socket.sendBufferSize = 256 * 1024 }
    }

    private fun pumpClientToUpstream(
        rawIn: InputStream,
        rawOut: OutputStream,
        upHost: String,
        upPort: Int,
        proxyPort: Int,
    ) {
        val input = BufferedInputStream(rawIn, 16 * 1024)
        val output = BufferedOutputStream(rawOut, 16 * 1024)
        val copyBuf = ByteArray(64 * 1024)
        val upstreamAuthority = if (upPort == 554) upHost else "$upHost:$upPort"
        val proxyAuthority = "127.0.0.1:$proxyPort"

        try {
            while (true) {
                input.mark(1)
                val first = input.read()
                if (first == -1) break

                if (first == INTERLEAVED_MAGIC) {
                    forwardInterleavedFrame(input, output, copyBuf)
                    continue
                }

                input.reset()
                val headerLines = readHeaderLines(input) ?: break
                if (headerLines.isEmpty()) continue

                val hasDigestAuth = headerLines.any {
                    it.startsWith("Authorization:", ignoreCase = true) &&
                        it.contains("Digest", ignoreCase = true)
                }
                val contentLength = extractContentLength(headerLines)

                val rewrittenHeaders = headerLines.mapIndexed { idx, line ->
                    when {
                        idx == 0 && !hasDigestAuth -> line.replace("rtsp://$proxyAuthority", "rtsp://$upstreamAuthority", ignoreCase = true)
                        line.startsWith("Host:", ignoreCase = true) -> "Host: $upstreamAuthority"
                        else -> line
                    }
                }

                writeHeaders(output, rewrittenHeaders)
                if (contentLength > 0) {
                    copyExactBytes(input, output, contentLength, copyBuf)
                }
                output.flush()
            }
        } catch (_: IOException) {
            // Stream closed cleanly
        }
    }

    private fun pumpUpstreamToClient(
        rawIn: InputStream,
        rawOut: OutputStream,
        upHost: String,
        upPort: Int,
        proxyPort: Int,
    ) {
        val input = BufferedInputStream(rawIn, 64 * 1024)
        val output = BufferedOutputStream(rawOut, 64 * 1024)
        val copyBuf = ByteArray(64 * 1024)
        val proxyBase = "rtsp://127.0.0.1:$proxyPort"
        val upRegex = Regex("rtsp://${Regex.escape(upHost)}(?::${upPort})?", RegexOption.IGNORE_CASE)
        var waitingForKeyframe = true
        var firstVideoRtpAtMs = 0L
        var loggedSdp = false
        var loggedInBandSps = false
        var loggedInBandPps = false
        var seenNalLog = 0
        val seenNalTypes = HashSet<String>(8)
        var droppedPFrames = 0

        try {
            while (true) {
                input.mark(1)
                val first = input.read()
                if (first == -1) break

                if (first == INTERLEAVED_MAGIC) {
                    val channel = input.read()
                    val lenHi = input.read()
                    val lenLo = input.read()
                    if (channel < 0 || lenHi < 0 || lenLo < 0) throw EOFException("Truncated interleaved header")
                    val frameLen = ((lenHi and 0xFF) shl 8) or (lenLo and 0xFF)
                    val frameBytes = readExactBytes(input, frameLen)

                    // Inspect RTP H.264 packets on channel 0 for initial clean keyframe gating & diagnostics
                    if (channel == 0 && frameLen >= 13) {
                        val nalTag = inspectRtpH264Nal(frameBytes)
                        if (seenNalLog < 8 && nalTag != null && seenNalTypes.add(nalTag)) {
                            seenNalLog++
                            ChickSightLogger.d(
                                ChickSightLogger.TAG_RTSP,
                                "RTP H264 NAL seen: $nalTag (len=$frameLen)",
                            )
                        }
                        if (!loggedInBandSps || !loggedInBandPps) {
                            val hdrLen = getRtpHeaderLength(frameBytes)
                            if (hdrLen != null) {
                                logInBandParamSets(frameBytes, hdrLen,
                                    onSps = { hex ->
                                        if (!loggedInBandSps) {
                                            loggedInBandSps = true
                                            ChickSightLogger.i(ChickSightLogger.TAG_RTSP, "In-band SPS: $hex")
                                        }
                                    },
                                    onPps = { hex ->
                                        if (!loggedInBandPps) {
                                            loggedInBandPps = true
                                            ChickSightLogger.i(ChickSightLogger.TAG_RTSP, "In-band PPS: $hex")
                                        }
                                    },
                                )
                            }
                        }

                        if (waitingForKeyframe) {
                            val nowMs = System.currentTimeMillis()
                            if (firstVideoRtpAtMs == 0L) firstVideoRtpAtMs = nowMs
                            val isSyncPacket = isH264KeyframeOrParamSet(frameBytes)
                            val timedOut = (nowMs - firstVideoRtpAtMs) >= KEYFRAME_WAIT_TIMEOUT_MS
                            if (isSyncPacket || timedOut) {
                                waitingForKeyframe = false
                                ChickSightLogger.i(
                                    ChickSightLogger.TAG_RTSP,
                                    if (isSyncPacket) {
                                        "Synced on clean H264 $nalTag after dropping $droppedPFrames orphan pkt(s)"
                                    } else {
                                        "Keyframe gate timeout (${KEYFRAME_WAIT_TIMEOUT_MS}ms) after dropping $droppedPFrames pkt(s) — forwarding live"
                                    },
                                )
                            } else {
                                droppedPFrames++
                                continue
                            }
                        }
                    }

                    output.write(INTERLEAVED_MAGIC)
                    output.write(channel)
                    output.write(lenHi)
                    output.write(lenLo)
                    output.write(frameBytes)
                    if (input.available() == 0) {
                        output.flush()
                    }
                    continue
                }

                input.reset()
                val headerLines = readHeaderLines(input) ?: break
                if (headerLines.isEmpty()) continue

                val contentLength = extractContentLength(headerLines)
                val isSdp = headerLines.any {
                    it.startsWith("Content-Type:", ignoreCase = true) &&
                        it.contains("application/sdp", ignoreCase = true)
                }

                if (isSdp && contentLength in 1..65_536) {
                    val bodyBytes = readExactBytes(input, contentLength)
                    val rawSdp = bodyBytes.toString(Charsets.UTF_8)
                    if (!loggedSdp) {
                        loggedSdp = true
                        val summary = rawSdp.replace("\r\n", " | ").replace("\n", " | ").take(600)
                        ChickSightLogger.i(ChickSightLogger.TAG_RTSP, "SDP raw: $summary")
                    }
                    val (sanitizedSdp, patchedCount) = sanitizeSdp(rawSdp, upRegex, proxyBase)
                    val outBytes = sanitizedSdp.toByteArray(Charsets.UTF_8)

                    val outHeaders = headerLines.map { line ->
                        when {
                            line.startsWith("Content-Length:", ignoreCase = true) -> "Content-Length: ${outBytes.size}"
                            line.startsWith("Content-Base:", ignoreCase = true) ||
                                line.startsWith("Location:", ignoreCase = true) -> line.replace(upRegex, proxyBase)
                            else -> line
                        }
                    }

                    if (patchedCount > 0) {
                        ChickSightLogger.i(
                            ChickSightLogger.TAG_RTSP,
                            "Sanitized $patchedCount malformed SDP line(s) (${bodyBytes.size}B -> ${outBytes.size}B)",
                        )
                    } else {
                        ChickSightLogger.d(
                            ChickSightLogger.TAG_RTSP,
                            "SDP passed through unchanged (${bodyBytes.size}B)",
                        )
                    }

                    writeHeaders(output, outHeaders)
                    output.write(outBytes)
                    output.flush()
                } else {
                    val outHeaders = headerLines.map { line ->
                        if (line.startsWith("Content-Base:", ignoreCase = true) ||
                            line.startsWith("Location:", ignoreCase = true)
                        ) {
                            line.replace(upRegex, proxyBase)
                        } else {
                            line
                        }
                    }
                    writeHeaders(output, outHeaders)
                    if (contentLength > 0) {
                        copyExactBytes(input, output, contentLength, copyBuf)
                    }
                    output.flush()
                }
            }
        } catch (_: IOException) {
            // Stream closed cleanly
        }
    }

    private fun inspectRtpH264Nal(rtp: ByteArray): String? {
        val headerLen = getRtpHeaderLength(rtp) ?: return null
        if (headerLen >= rtp.size) return null
        val nalHeader = rtp[headerLen].toInt() and 0xFF
        val nalType = nalHeader and 0x1F
        return when (nalType) {
            1 -> "P(1)"
            5 -> "IDR(5)"
            6 -> "SEI(6)"
            7 -> "SPS(7)"
            8 -> "PPS(8)"
            24 -> "STAP-A(24)"
            28 -> {
                if (headerLen + 1 < rtp.size) {
                    val fuHeader = rtp[headerLen + 1].toInt() and 0xFF
                    val start = (fuHeader and 0x80) != 0
                    val innerType = fuHeader and 0x1F
                    if (start) "FU-A:S/$innerType" else "FU-A/$innerType"
                } else {
                    "FU-A(28)"
                }
            }
            else -> "NAL($nalType)"
        }
    }

    private fun logInBandParamSets(
        rtp: ByteArray,
        headerLen: Int,
        onSps: (String) -> Unit,
        onPps: (String) -> Unit,
    ) {
        if (headerLen >= rtp.size) return
        val nalType = rtp[headerLen].toInt() and 0x1F
        fun toHex(start: Int, len: Int): String {
            val end = minOf(rtp.size, start + minOf(len, 48))
            val sb = StringBuilder((end - start) * 2)
            for (i in start until end) {
                sb.append("%02x".format(rtp[i]))
            }
            return sb.toString()
        }
        when (nalType) {
            7 -> onSps(toHex(headerLen, rtp.size - headerLen))
            8 -> onPps(toHex(headerLen, rtp.size - headerLen))
            24 -> {
                var pos = headerLen + 1
                while (pos + 2 < rtp.size) {
                    val nLen = ((rtp[pos].toInt() and 0xFF) shl 8) or (rtp[pos + 1].toInt() and 0xFF)
                    pos += 2
                    if (nLen <= 0 || pos >= rtp.size) break
                    val innerType = rtp[pos].toInt() and 0x1F
                    if (innerType == 7) onSps(toHex(pos, nLen))
                    if (innerType == 8) onPps(toHex(pos, nLen))
                    pos += nLen
                }
            }
        }
    }

    private fun isH264KeyframeOrParamSet(rtp: ByteArray): Boolean {
        val headerLen = getRtpHeaderLength(rtp) ?: return false
        if (headerLen >= rtp.size) return false
        val nalType = rtp[headerLen].toInt() and 0x1F
        return when (nalType) {
            5, 7, 8 -> true // IDR, SPS, PPS
            24 -> {
                // STAP-A: check if any aggregated NAL inside is SPS(7), PPS(8), or IDR(5)
                var pos = headerLen + 1
                while (pos + 2 < rtp.size) {
                    val nLen = ((rtp[pos].toInt() and 0xFF) shl 8) or (rtp[pos + 1].toInt() and 0xFF)
                    pos += 2
                    if (nLen <= 0 || pos >= rtp.size) break
                    val innerType = rtp[pos].toInt() and 0x1F
                    if (innerType == 5 || innerType == 7 || innerType == 8) return true
                    pos += nLen
                }
                false
            }
            28 -> {
                // FU-A: only the START fragment of an IDR(5) or SPS(7)
                if (headerLen + 1 < rtp.size) {
                    val fuHeader = rtp[headerLen + 1].toInt() and 0xFF
                    val isStart = (fuHeader and 0x80) != 0
                    val innerType = fuHeader and 0x1F
                    isStart && (innerType == 5 || innerType == 7 || innerType == 8)
                } else {
                    false
                }
            }
            else -> false
        }
    }

    private fun getRtpHeaderLength(rtp: ByteArray): Int? {
        if (rtp.size < 12) return null
        val b0 = rtp[0].toInt() and 0xFF
        val version = (b0 ushr 6) and 0x03
        if (version != 2) return null
        val csrcCount = b0 and 0x0F
        val hasExt = (b0 and 0x10) != 0
        var offset = 12 + csrcCount * 4
        if (hasExt) {
            if (offset + 4 > rtp.size) return null
            val extWords = ((rtp[offset + 2].toInt() and 0xFF) shl 8) or (rtp[offset + 3].toInt() and 0xFF)
            offset += 4 + extWords * 4
        }
        return if (offset < rtp.size) offset else null
    }

    private fun forwardInterleavedFrame(input: InputStream, output: OutputStream, buf: ByteArray) {
        val channel = input.read()
        val lenHi = input.read()
        val lenLo = input.read()
        if (channel < 0 || lenHi < 0 || lenLo < 0) throw EOFException("Truncated interleaved header")
        val frameLen = ((lenHi and 0xFF) shl 8) or (lenLo and 0xFF)

        output.write(INTERLEAVED_MAGIC)
        output.write(channel)
        output.write(lenHi)
        output.write(lenLo)
        copyExactBytes(input, output, frameLen, buf)
        if (input.available() == 0) {
            output.flush()
        }
    }

    private fun readHeaderLines(input: InputStream): List<String>? {
        val lines = mutableListOf<String>()
        while (true) {
            val line = readAsciiLine(input) ?: return if (lines.isEmpty()) null else lines
            if (line.isEmpty()) break
            lines.add(line)
            if (lines.size > 128) throw IOException("Too many RTSP headers")
        }
        return lines
    }

    private fun readAsciiLine(input: InputStream): String? {
        val baos = ByteArrayOutputStream(128)
        while (true) {
            val b = input.read()
            if (b == -1) {
                return if (baos.size() == 0) null else baos.toString(Charsets.ISO_8859_1.name())
            }
            if (b == '\n'.code) break
            if (b != '\r'.code) {
                baos.write(b)
                if (baos.size() > 8192) throw IOException("RTSP header line too long")
            }
        }
        return baos.toString(Charsets.ISO_8859_1.name())
    }

    private fun writeHeaders(output: OutputStream, lines: List<String>) {
        for (line in lines) {
            output.write(line.toByteArray(Charsets.ISO_8859_1))
            output.write(CRLF)
        }
        output.write(CRLF)
    }

    private fun extractContentLength(headers: List<String>): Int {
        for (line in headers) {
            if (line.startsWith("Content-Length:", ignoreCase = true)) {
                return line.substringAfter(":").trim().toIntOrNull()?.coerceAtLeast(0) ?: 0
            }
        }
        return 0
    }

    private fun readExactBytes(input: InputStream, count: Int): ByteArray {
        val out = ByteArray(count)
        var offset = 0
        while (offset < count) {
            val n = input.read(out, offset, count - offset)
            if (n < 0) throw EOFException("Unexpected EOF while reading SDP")
            offset += n
        }
        return out
    }

    private fun copyExactBytes(input: InputStream, output: OutputStream, count: Int, buf: ByteArray) {
        var remaining = count
        while (remaining > 0) {
            val toRead = minOf(remaining, buf.size)
            val n = input.read(buf, 0, toRead)
            if (n < 0) throw EOFException("Unexpected EOF while streaming payload")
            output.write(buf, 0, n)
            remaining -= n
        }
    }

    companion object {
        private const val INTERLEAVED_MAGIC = 0x24 // '$'
        private const val KEYFRAME_WAIT_TIMEOUT_MS = 2_500L
        private val CRLF = byteArrayOf('\r'.code.toByte(), '\n'.code.toByte())

        internal fun sanitizeSdp(
            rawSdp: String,
            upstreamRtspRegex: Regex? = null,
            proxyBase: String? = null,
        ): Pair<String, Int> {
            val rawLines = rawSdp.replace("\r\n", "\n").replace("\r", "\n").split("\n")
            val outLines = ArrayList<String>(rawLines.size)
            var patched = 0

            for (rawLine in rawLines) {
                val line = rawLine.trimEnd()
                if (line.isEmpty()) continue

                when {
                    // RFC 4566 / Media3 strict check: empty `s=` (or whitespace-only `s=   `) crashes SessionDescriptionParser!
                    line.startsWith("s=") && line.substring(2).isBlank() -> {
                        outLines.add("s=reCamera")
                        patched++
                    }
                    // Guard against empty `i=` session/media info line as well
                    line.startsWith("i=") && line.substring(2).isBlank() -> {
                        outLines.add("i=stream")
                        patched++
                    }
                    // Keep a=control absolute URLs pointed at the local proxy
                    line.startsWith("a=control:", ignoreCase = true) && upstreamRtspRegex != null && proxyBase != null -> {
                        outLines.add(line.replace(upstreamRtspRegex, proxyBase))
                    }
                    // Validate & repair malformed H.264 sprop-parameter-sets SPS so Media3 doesn't crash on HandlerThread
                    line.startsWith("a=fmtp:", ignoreCase = true) -> {
                        val (fixedFmtp, reason) = H264SdpSanitizer.sanitizeFmtpLine(line)
                        if (reason != null) {
                            ChickSightLogger.w(ChickSightLogger.TAG_RTSP, "SDP fmtp fix: $reason")
                            patched++
                        }
                        outLines.add(fixedFmtp)
                    }
                    else -> {
                        outLines.add(line)
                    }
                }
            }
            val result = outLines.joinToString(separator = "\r\n", postfix = "\r\n")
            return result to patched
        }

        private fun parseUpstream(cleanUrl: String): Pair<String, Int>? {
            return try {
                val uri = URI(cleanUrl)
                val host = uri.host?.takeIf { it.isNotBlank() } ?: return null
                val port = if (uri.port in 1..65535) uri.port else 554
                host to port
            } catch (_: Exception) {
                val noScheme = cleanUrl.substringAfter("://").substringBefore("/")
                val hostPort = noScheme.substringAfter("@")
                val host = hostPort.substringBefore(":").trim()
                if (host.isEmpty()) return null
                val port = hostPort.substringAfter(":", "554").toIntOrNull()?.coerceIn(1, 65535) ?: 554
                host to port
            }
        }

        private fun rewriteToLocal(cleanUrl: String, localPort: Int): String {
            val schemeEnd = cleanUrl.indexOf("://")
            if (schemeEnd < 0) return cleanUrl
            val scheme = cleanUrl.substring(0, schemeEnd + 3)
            val rest = cleanUrl.substring(schemeEnd + 3)
            val slashIdx = rest.indexOf('/')
            val authority = if (slashIdx >= 0) rest.substring(0, slashIdx) else rest
            val pathAndQuery = if (slashIdx >= 0) rest.substring(slashIdx) else ""
            val atIdx = authority.lastIndexOf('@')
            val userInfo = if (atIdx >= 0) authority.substring(0, atIdx + 1) else ""
            return "$scheme${userInfo}127.0.0.1:$localPort$pathAndQuery"
        }
    }
}
