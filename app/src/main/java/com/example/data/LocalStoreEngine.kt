package com.example.data

import android.content.Context
import com.example.model.AlertItem
import com.example.model.AlertSeverity
import com.example.model.BatchStatus
import com.example.model.CameraConfig
import com.example.model.CoordFormat
import com.example.model.DailyTrendItem
import com.example.model.DashboardPayload
import com.example.model.DetectedBox
import com.example.model.DetectionSnapshot
import com.example.model.DocBatch
import com.example.model.LineDirection
import com.example.model.LineOrientation
import com.example.model.UserProfile
import com.example.tracker.YoloParser
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.security.MessageDigest
import java.security.SecureRandom
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.util.Locale
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

class UnauthorizedException(message: String = "Sesi berakhir, silakan masuk kembali.") : Exception(message)

class LocalStoreEngine(context: Context) {

    private val storeFile = File(context.filesDir, "chicksight_local_store_v2.json")
    private val lock = Any()
    private val random = SecureRandom()

    private fun readRoot(): JSONObject {
        if (!storeFile.exists()) return emptyRoot()
        return try {
            JSONObject(storeFile.readText())
        } catch (_: Exception) {
            emptyRoot()
        }
    }

    private fun writeRoot(root: JSONObject) {
        storeFile.writeText(root.toString())
    }

    private fun emptyRoot(): JSONObject = JSONObject().apply {
        put("users", JSONArray())
        put("sessions", JSONArray())
        put("cameraConfigs", JSONArray())
        put("batches", JSONArray())
        put("detectionSnapshots", JSONArray())
        put("alerts", JSONArray())
        put("seq", JSONObject().apply {
            put("user", 1)
            put("config", 1)
            put("batch", 1)
            put("snapshot", 1)
            put("alert", 1)
        })
    }

    private fun nextSeq(root: JSONObject, key: String): Int {
        val seq = root.optJSONObject("seq") ?: JSONObject().also { root.put("seq", it) }
        val curr = seq.optInt(key, 1)
        seq.put(key, curr + 1)
        return curr
    }

    private fun sha256Hex(input: String): String {
        val digest = MessageDigest.getInstance("SHA-256").digest(input.toByteArray(Charsets.UTF_8))
        return digest.joinToString("") { "%02x".format(it) }
    }

    private fun randomHex(byteLen: Int = 24): String {
        val bytes = ByteArray(byteLen)
        random.nextBytes(bytes)
        return bytes.joinToString("") { "%02x".format(it) }
    }

    private fun hashPassword(password: String): String {
        val salt = randomHex(16)
        val hash = sha256Hex("$salt:$password")
        return "$salt:$hash"
    }

    private fun verifyPassword(password: String, stored: String): Boolean {
        val parts = stored.split(":")
        if (parts.size != 2) return false
        return sha256Hex("${parts[0]}:$password") == parts[1]
    }

    private fun authenticate(root: JSONObject, token: String?): JSONObject? {
        if (token.isNullOrBlank()) return null
        val tokenHash = sha256Hex(token)
        val nowIso = Instant.now().toString()
        val sessions = root.optJSONArray("sessions") ?: return null
        var matchedUserId: Int? = null
        for (i in 0 until sessions.length()) {
            val s = sessions.optJSONObject(i) ?: continue
            if (s.optString("tokenHash") == tokenHash && s.optString("expiresAt") > nowIso) {
                matchedUserId = s.optInt("userId", -1)
                break
            }
        }
        if (matchedUserId == null || matchedUserId < 0) return null
        val users = root.optJSONArray("users") ?: return null
        for (i in 0 until users.length()) {
            val u = users.optJSONObject(i) ?: continue
            if (u.optInt("id", -1) == matchedUserId) return u
        }
        return null
    }

    private fun getOrCreateCameraConfigObj(root: JSONObject, userId: Int): JSONObject {
        val configs = root.optJSONArray("cameraConfigs") ?: JSONArray().also { root.put("cameraConfigs", it) }
        for (i in 0 until configs.length()) {
            val c = configs.optJSONObject(i) ?: continue
            if (c.optInt("userId") == userId) {
                val orient = LineOrientation.fromWire(c.optString("lineOrientation"))
                c.put("lineOrientation", orient.wireValue)
                val dir = LineDirection.fromWire(c.optString("lineDirection"), orient)
                c.put("lineDirection", dir.wireValue)
                return c
            }
        }
        val created = JSONObject().apply {
            put("id", nextSeq(root, "config"))
            put("userId", userId)
            put("name", "Kamera Prosotan 01")
            put("wsUrl", "")
            put("mjpegUrl", "")
            put("modelName", "Deteksi DOC Prosotan")
            put("coordFormat", "center")
            put("confidenceThreshold", 0.45)
            put("targetBoxCapacity", 100)
            put("lineOrientation", "horizontal")
            put("linePosition", 0.55)
            put("lineDirection", "top_to_bottom")
            put("updatedAt", Instant.now().toString())
        }
        configs.put(created)
        writeRoot(root)
        return created
    }

    fun hasUsers(): Boolean = synchronized(lock) {
        val root = readRoot()
        (root.optJSONArray("users")?.length() ?: 0) > 0
    }

    fun register(name: String, email: String, password: String): Pair<String, UserProfile> = synchronized(lock) {
        val cleanEmail = email.trim().lowercase(Locale.ROOT)
        val cleanName = name.trim()
        if (cleanEmail.isEmpty() || !Regex("^[^\\s@]+@[^\\s@]+\\.[^\\s@]+$").matches(cleanEmail)) {
            throw IllegalArgumentException("Email tidak valid")
        }
        if (cleanName.length !in 2..80) {
            throw IllegalArgumentException("Nama harus antara 2 hingga 80 karakter")
        }
        if (password.length !in 8..128) {
            throw IllegalArgumentException("Kata sandi minimal 8 karakter")
        }

        val root = readRoot()
        val users = root.optJSONArray("users") ?: JSONArray().also { root.put("users", it) }
        for (i in 0 until users.length()) {
            if (users.optJSONObject(i)?.optString("email") == cleanEmail) {
                throw IllegalArgumentException("Email sudah terdaftar")
            }
        }

        val role = if (users.length() == 0) "admin" else "operator"
        val userId = nextSeq(root, "user")
        val userObj = JSONObject().apply {
            put("id", userId)
            put("email", cleanEmail)
            put("name", cleanName)
            put("role", role)
            put("passwordHash", hashPassword(password))
            put("createdAt", Instant.now().toString())
        }
        users.put(userObj)
        getOrCreateCameraConfigObj(root, userId)

        val rawToken = randomHex(32)
        val sessions = root.optJSONArray("sessions") ?: JSONArray().also { root.put("sessions", it) }
        sessions.put(JSONObject().apply {
            put("tokenHash", sha256Hex(rawToken))
            put("userId", userId)
            put("expiresAt", Instant.now().plusSeconds(30L * 86400L).toString())
        })
        writeRoot(root)
        rawToken to UserProfile(userId, cleanEmail, cleanName, role)
    }

    fun login(email: String, password: String): Pair<String, UserProfile> = synchronized(lock) {
        val cleanEmail = email.trim().lowercase(Locale.ROOT)
        val root = readRoot()
        val users = root.optJSONArray("users") ?: JSONArray()
        var found: JSONObject? = null
        for (i in 0 until users.length()) {
            val u = users.optJSONObject(i) ?: continue
            if (u.optString("email") == cleanEmail) {
                found = u
                break
            }
        }
        if (found == null || !verifyPassword(password, found.optString("passwordHash"))) {
            throw IllegalArgumentException("Email atau kata sandi salah")
        }
        val userId = found.getInt("id")
        getOrCreateCameraConfigObj(root, userId)
        val rawToken = randomHex(32)
        val sessions = root.optJSONArray("sessions") ?: JSONArray().also { root.put("sessions", it) }
        sessions.put(JSONObject().apply {
            put("tokenHash", sha256Hex(rawToken))
            put("userId", userId)
            put("expiresAt", Instant.now().plusSeconds(30L * 86400L).toString())
        })
        writeRoot(root)
        rawToken to UserProfile(userId, found.getString("email"), found.getString("name"), found.getString("role"))
    }

    fun logout(token: String?) = synchronized(lock) {
        if (token.isNullOrBlank()) return@synchronized
        val root = readRoot()
        val th = sha256Hex(token)
        val sessions = root.optJSONArray("sessions") ?: return@synchronized
        val kept = JSONArray()
        for (i in 0 until sessions.length()) {
            val s = sessions.optJSONObject(i) ?: continue
            if (s.optString("tokenHash") != th) kept.put(s)
        }
        root.put("sessions", kept)
        writeRoot(root)
    }

    fun me(token: String?): UserProfile = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        UserProfile(u.getInt("id"), u.getString("email"), u.getString("name"), u.getString("role"))
    }

    fun updateCameraConfig(token: String?, updated: CameraConfig): CameraConfig = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val cfg = getOrCreateCameraConfigObj(root, u.getInt("id"))
        if (updated.name.isNotBlank()) cfg.put("name", updated.name.trim().take(80))
        cfg.put("wsUrl", updated.wsUrl.trim().take(500))
        cfg.put("mjpegUrl", updated.mjpegUrl.trim().take(500))
        if (updated.modelName.isNotBlank()) cfg.put("modelName", updated.modelName.trim().take(80))
        cfg.put("coordFormat", updated.coordFormat.wireValue)
        cfg.put("confidenceThreshold", min(0.99, max(0.1, updated.confidenceThreshold)))
        cfg.put("targetBoxCapacity", min(2000, max(1, updated.targetBoxCapacity)))
        val dir = updated.lineDirection
        val orient = YoloParser.getOrientationForDirection(dir)
        cfg.put("lineDirection", dir.wireValue)
        cfg.put("lineOrientation", orient.wireValue)
        cfg.put("linePosition", min(0.9, max(0.1, updated.linePosition)))
        cfg.put("updatedAt", Instant.now().toString())
        writeRoot(root)
        parseCameraConfig(cfg)
    }

    fun getBatches(token: String?): List<DocBatch> = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val userId = u.getInt("id")
        val arr = root.optJSONArray("batches") ?: JSONArray()
        val list = mutableListOf<DocBatch>()
        for (i in 0 until arr.length()) {
            val obj = arr.optJSONObject(i) ?: continue
            if (obj.optInt("userId") == userId) list.add(parseDocBatch(obj))
        }
        list.sortedByDescending { it.startedAt }
    }

    fun createBatch(
        token: String?,
        batchCode: String,
        hatcherySource: String,
        strain: String,
        targetCount: Int,
        notes: String = "",
        activate: Boolean = true,
    ): DocBatch = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val userId = u.getInt("id")
        val batches = root.optJSONArray("batches") ?: JSONArray().also { root.put("batches", it) }

        val nowIso = Instant.now().toString()
        if (activate) {
            for (i in 0 until batches.length()) {
                val b = batches.optJSONObject(i) ?: continue
                if (b.optInt("userId") == userId && b.optString("status") == "active") {
                    b.put("status", "completed")
                    b.put("completedAt", nowIso)
                }
            }
        }

        val todayCompact = LocalDate.now().format(DateTimeFormatter.BASIC_ISO_DATE)
        val suffix = (100 + random.nextInt(900)).toString()
        val cleanCode = batchCode.trim().take(64).ifEmpty { "SESI-$todayCompact-$suffix" }
        val cleanSource = hatcherySource.trim().take(80).ifEmpty { "Prosotan Jalur 1" }
        val cleanStrain = strain.trim().take(80).ifEmpty { "Broiler Cobb 500" }
        val clampedTarget = min(2000, max(1, targetCount))

        val created = JSONObject().apply {
            put("id", nextSeq(root, "batch"))
            put("userId", userId)
            put("batchCode", cleanCode)
            put("hatcherySource", cleanSource)
            put("strain", cleanStrain)
            put("targetCount", clampedTarget)
            put("countedTotal", 0)
            put("avgConfidence", 0.0)
            put("status", "active")
            put("notes", notes.trim().take(500))
            put("startedAt", nowIso)
            put("completedAt", JSONObject.NULL)
        }
        batches.put(created)
        writeRoot(root)
        parseDocBatch(created)
    }

    fun updateBatchStatus(token: String?, batchId: Int, status: BatchStatus): DocBatch = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val userId = u.getInt("id")
        val batches = root.optJSONArray("batches") ?: JSONArray()
        var found: JSONObject? = null
        for (i in 0 until batches.length()) {
            val b = batches.optJSONObject(i) ?: continue
            if (b.optInt("id") == batchId && b.optInt("userId") == userId) {
                found = b
                break
            }
        }
        val target = found ?: throw IllegalArgumentException("Sesi tidak ditemukan")
        target.put("status", status.wireValue)
        if (status == BatchStatus.COMPLETED && target.isNull("completedAt")) {
            target.put("completedAt", Instant.now().toString())
        }
        writeRoot(root)
        parseDocBatch(target)
    }

    fun deleteBatch(token: String?, batchId: Int) = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val userId = u.getInt("id")
        val batches = root.optJSONArray("batches") ?: return@synchronized
        val kept = JSONArray()
        for (i in 0 until batches.length()) {
            val b = batches.optJSONObject(i) ?: continue
            if (!(b.optInt("id") == batchId && b.optInt("userId") == userId)) kept.put(b)
        }
        root.put("batches", kept)
        writeRoot(root)
    }

    fun getSnapshots(token: String?, limit: Int = 100): List<DetectionSnapshot> = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val userId = u.getInt("id")
        val arr = root.optJSONArray("detectionSnapshots") ?: JSONArray()
        val list = mutableListOf<DetectionSnapshot>()
        for (i in 0 until arr.length()) {
            val obj = arr.optJSONObject(i) ?: continue
            if (obj.optInt("userId") == userId) list.add(parseSnapshot(obj))
        }
        list.sortedByDescending { it.recordedAt }.take(min(200, max(1, limit)))
    }

    fun saveSnapshot(
        token: String?,
        boxes: List<DetectedBox>,
        crossedDelta: Int,
        avgConfidence: Double,
        inferenceMs: Double,
        fps: Double,
        source: String,
    ): DetectionSnapshot = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val userId = u.getInt("id")
        val cfg = getOrCreateCameraConfigObj(root, userId)
        val batches = root.optJSONArray("batches") ?: JSONArray()
        var activeBatchObj: JSONObject? = null
        for (i in 0 until batches.length()) {
            val b = batches.optJSONObject(i) ?: continue
            if (b.optInt("userId") == userId && b.optString("status") == "active") {
                if (activeBatchObj == null || b.optString("startedAt") > activeBatchObj.optString("startedAt")) {
                    activeBatchObj = b
                }
            }
        }

        val cleanDelta = max(0, crossedDelta)
        val boxesArr = JSONArray().apply {
            boxes.forEach { box ->
                put(JSONObject().apply {
                    put("x", box.x)
                    put("y", box.y)
                    put("w", box.w)
                    put("h", box.h)
                    put("conf", box.conf)
                    put("label", box.label)
                    if (box.trackId != null) put("trackId", box.trackId)
                    put("pastLine", box.pastLine)
                })
            }
        }

        val snapObj = JSONObject().apply {
            put("id", nextSeq(root, "snapshot"))
            put("userId", userId)
            put("batchId", activeBatchObj?.optInt("id") ?: JSONObject.NULL)
            put("totalCount", boxes.size)
            put("avgConfidence", avgConfidence)
            put("inferenceMs", inferenceMs)
            put("fps", fps)
            put("source", if (source == "manual_snapshot") "manual_snapshot" else "recamera_ws")
            put("boxes", boxesArr)
            put("recordedAt", Instant.now().toString())
        }

        val snaps = root.optJSONArray("detectionSnapshots") ?: JSONArray().also { root.put("detectionSnapshots", it) }
        snaps.put(snapObj)

        if (activeBatchObj != null) {
            if (cleanDelta > 0) {
                activeBatchObj.put("countedTotal", activeBatchObj.optInt("countedTotal", 0) + cleanDelta)
            }
            activeBatchObj.put("avgConfidence", avgConfidence)
        }

        val targetCap = activeBatchObj?.optInt("targetCount") ?: cfg.optInt("targetBoxCapacity", 100)
        val effectiveTotal = activeBatchObj?.optInt("countedTotal") ?: boxes.size
        val alerts = root.optJSONArray("alerts") ?: JSONArray().also { root.put("alerts", it) }

        if (effectiveTotal > targetCap) {
            alerts.put(JSONObject().apply {
                put("id", nextSeq(root, "alert"))
                put("userId", userId)
                put("severity", "critical")
                put("title", "Target Sesi DOC Terlampaui")
                put("message", "Total hitungan mencapai $effectiveTotal ekor DOC (target $targetCap ekor).")
                put("isRead", false)
                put("createdAt", Instant.now().toString())
            })
        } else if (boxes.size >= 10) {
            alerts.put(JSONObject().apply {
                put("id", nextSeq(root, "alert"))
                put("userId", userId)
                put("severity", "warning")
                put("title", "Kepadatan Tinggi di Prosotan")
                put("message", "Terdeteksi ${boxes.size} ekor sekaligus di jalur prosotan. Periksa kelancaran luncuran DOC.")
                put("isRead", false)
                put("createdAt", Instant.now().toString())
            })
        }

        writeRoot(root)
        parseSnapshot(snapObj)
    }

    fun getDashboard(token: String?): DashboardPayload = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val userId = u.getInt("id")
        val cfg = parseCameraConfig(getOrCreateCameraConfigObj(root, userId))

        val batchesArr = root.optJSONArray("batches") ?: JSONArray()
        val userBatches = mutableListOf<DocBatch>()
        for (i in 0 until batchesArr.length()) {
            val b = batchesArr.optJSONObject(i) ?: continue
            if (b.optInt("userId") == userId) userBatches.add(parseDocBatch(b))
        }
        userBatches.sortByDescending { it.startedAt }
        val activeBatch = userBatches.firstOrNull { it.status == BatchStatus.ACTIVE }

        val snapsArr = root.optJSONArray("detectionSnapshots") ?: JSONArray()
        val userSnaps = mutableListOf<DetectionSnapshot>()
        for (i in 0 until snapsArr.length()) {
            val s = snapsArr.optJSONObject(i) ?: continue
            if (s.optInt("userId") == userId) userSnaps.add(parseSnapshot(s))
        }
        userSnaps.sortByDescending { it.recordedAt }
        val limitedSnaps = userSnaps.take(60)

        val alertsArr = root.optJSONArray("alerts") ?: JSONArray()
        val userAlerts = mutableListOf<AlertItem>()
        for (i in 0 until alertsArr.length()) {
            val a = alertsArr.optJSONObject(i) ?: continue
            if (a.optInt("userId") == userId) userAlerts.add(parseAlert(a))
        }
        userAlerts.sortByDescending { it.createdAt }
        val limitedAlerts = userAlerts.take(20)

        val zone = ZoneId.systemDefault()
        val today = LocalDate.now(zone)
        val todayTotalCounted = userBatches.filter {
            parseInstantDate(it.startedAt, zone) == today
        }.sumOf { it.countedTotal }

        val idLocale = Locale("id", "ID")
        val labelFormatter = DateTimeFormatter.ofPattern("dd MMM", idLocale)
        val dayKeys = (6 downTo 0).map { offset -> today.minusDays(offset.toLong()) }
        val dayBuckets = dayKeys.associate { date ->
            date.toString() to Pair(date.format(labelFormatter), intArrayOf(0, 0, 0))
        }

        for (b in userBatches) {
            val d = parseInstantDate(b.startedAt, zone)?.toString() ?: continue
            val bucket = dayBuckets[d] ?: continue
            bucket.second[0] += b.countedTotal
            bucket.second[1] += 1
            bucket.second[2] += 1
        }
        if (userBatches.isEmpty() && limitedSnaps.isNotEmpty()) {
            for (s in limitedSnaps) {
                val d = parseInstantDate(s.recordedAt, zone)?.toString() ?: continue
                val bucket = dayBuckets[d] ?: continue
                bucket.second[0] = max(bucket.second[0], s.totalCount)
                bucket.second[2] += 1
            }
        }

        val dailyTrend = dayKeys.map { date ->
            val key = date.toString()
            val entry = dayBuckets[key]!!
            DailyTrendItem(
                date = key,
                label = entry.first,
                total = entry.second[0],
                batches = entry.second[1],
                samples = entry.second[2],
            )
        }

        DashboardPayload(
            cameraConfig = cfg,
            activeBatch = activeBatch,
            latestSnapshot = limitedSnaps.firstOrNull(),
            batchesCount = userBatches.size,
            todayTotalCounted = todayTotalCounted,
            dailyTrend = dailyTrend,
            recentSnapshots = limitedSnaps.take(24).reversed(),
            alerts = limitedAlerts,
            unreadAlertsCount = limitedAlerts.count { !it.isRead },
        )
    }

    fun markAllAlertsRead(token: String?) = synchronized(lock) {
        val root = readRoot()
        val u = authenticate(root, token) ?: throw UnauthorizedException()
        val userId = u.getInt("id")
        val alerts = root.optJSONArray("alerts") ?: return@synchronized
        for (i in 0 until alerts.length()) {
            val a = alerts.optJSONObject(i) ?: continue
            if (a.optInt("userId") == userId) a.put("isRead", true)
        }
        writeRoot(root)
    }

    fun exportCsv(token: String?): String = synchronized(lock) {
        val rows = getSnapshots(token, limit = 200)
        val header = "id,recorded_at,batch_id,total_count,avg_confidence_pct,inference_ms,fps,source\n"
        val lines = rows.joinToString("\n") { r ->
            "${r.id},${r.recordedAt},${r.batchId ?: ""},${r.totalCount},${r.avgConfidence},${r.inferenceMs},${r.fps},${r.source}"
        }
        header + lines
    }

    private fun parseInstantDate(iso: String, zone: ZoneId): LocalDate? = try {
        Instant.parse(iso).atZone(zone).toLocalDate()
    } catch (_: Exception) {
        try {
            LocalDate.parse(iso.take(10))
        } catch (_: Exception) {
            null
        }
    }

    companion object {
        fun parseCameraConfig(obj: JSONObject): CameraConfig {
            val orient = LineOrientation.fromWire(obj.optString("lineOrientation"))
            val dir = LineDirection.fromWire(obj.optString("lineDirection"), orient)
            return CameraConfig(
                id = obj.optInt("id", 1),
                userId = obj.optInt("userId", 1),
                name = obj.optString("name", "Kamera Prosotan 01"),
                wsUrl = obj.optString("wsUrl", ""),
                mjpegUrl = obj.optString("mjpegUrl", ""),
                modelName = obj.optString("modelName", "Deteksi DOC Prosotan"),
                coordFormat = CoordFormat.fromWire(obj.optString("coordFormat")),
                confidenceThreshold = obj.optDouble("confidenceThreshold", 0.45),
                targetBoxCapacity = obj.optInt("targetBoxCapacity", 100),
                lineOrientation = YoloParser.getOrientationForDirection(dir),
                linePosition = obj.optDouble("linePosition", 0.55),
                lineDirection = dir,
                updatedAt = obj.optString("updatedAt", ""),
            )
        }

        fun parseDocBatch(obj: JSONObject): DocBatch = DocBatch(
            id = obj.optInt("id"),
            userId = obj.optInt("userId"),
            batchCode = obj.optString("batchCode"),
            hatcherySource = obj.optString("hatcherySource"),
            strain = obj.optString("strain"),
            targetCount = obj.optInt("targetCount", 100),
            countedTotal = obj.optInt("countedTotal", 0),
            avgConfidence = obj.optDouble("avgConfidence", 0.0),
            status = BatchStatus.fromWire(obj.optString("status")),
            notes = obj.optString("notes", ""),
            startedAt = obj.optString("startedAt", ""),
            completedAt = if (obj.isNull("completedAt")) null else obj.optString("completedAt", null),
        )

        fun parseSnapshot(obj: JSONObject): DetectionSnapshot {
            val boxesArr = obj.optJSONArray("boxes") ?: JSONArray()
            val boxes = mutableListOf<DetectedBox>()
            for (i in 0 until boxesArr.length()) {
                val b = boxesArr.optJSONObject(i) ?: continue
                boxes.add(
                    DetectedBox(
                        x = b.optDouble("x", 0.0),
                        y = b.optDouble("y", 0.0),
                        w = b.optDouble("w", 0.0),
                        h = b.optDouble("h", 0.0),
                        conf = b.optDouble("conf", 0.0),
                        label = b.optString("label", "DOC"),
                        trackId = if (b.isNull("trackId")) null else b.optString("trackId", null),
                        pastLine = b.optBoolean("pastLine", false),
                    )
                )
            }
            return DetectionSnapshot(
                id = obj.optInt("id"),
                userId = obj.optInt("userId"),
                batchId = if (obj.isNull("batchId")) null else obj.optInt("batchId"),
                totalCount = obj.optInt("totalCount", 0),
                avgConfidence = obj.optDouble("avgConfidence", 0.0),
                inferenceMs = obj.optDouble("inferenceMs", 0.0),
                fps = obj.optDouble("fps", 0.0),
                source = obj.optString("source", "recamera_ws"),
                boxes = boxes,
                recordedAt = obj.optString("recordedAt", ""),
            )
        }

        fun parseAlert(obj: JSONObject): AlertItem = AlertItem(
            id = obj.optInt("id"),
            userId = obj.optInt("userId"),
            severity = AlertSeverity.fromWire(obj.optString("severity")),
            title = obj.optString("title"),
            message = obj.optString("message"),
            isRead = obj.optBoolean("isRead", false),
            createdAt = obj.optString("createdAt", ""),
        )
    }
}
