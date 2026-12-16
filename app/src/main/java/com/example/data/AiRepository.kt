package com.example.data

import com.example.model.BackendMode
import com.example.model.DocBatch
import com.example.model.LiveDetectionState
import kotlinx.coroutines.delay

data class AiAnalysisResult(
    val text: String,
    val isPlaceholder: Boolean = false,
)

interface AiRepository {
    suspend fun analyzeChute(
        question: String,
        backendMode: BackendMode,
        nodeRedUrl: String,
        token: String?,
        liveFrame: LiveDetectionState?,
        activeBatch: DocBatch?,
        includeFrame: Boolean,
    ): AiAnalysisResult
}

/**
 * Routes AI Inspector requests to the connected Node-RED server when available,
 * and falls back to a clearly labeled placeholder implementation in local mode
 * when Firebase AI Logic is not enabled.
 */
class ChickSightAiRepository(
    private val nodeRedClient: NodeRedApiClient,
) : AiRepository {

    override suspend fun analyzeChute(
        question: String,
        backendMode: BackendMode,
        nodeRedUrl: String,
        token: String?,
        liveFrame: LiveDetectionState?,
        activeBatch: DocBatch?,
        includeFrame: Boolean,
    ): AiAnalysisResult {
        if (backendMode == BackendMode.NODERED && nodeRedUrl.isNotBlank() && !token.isNullOrBlank()) {
            val frameData = if (includeFrame) liveFrame?.imageBase64 else null
            val analysis = nodeRedClient.analyzeAi(
                baseUrl = nodeRedUrl,
                token = token,
                question = question,
                liveTotalCount = liveFrame?.totalCount,
                liveInZoneCount = liveFrame?.inZoneCount,
                liveAvgConf = liveFrame?.avgConfidence,
                liveFps = liveFrame?.fps,
                frameBase64 = frameData,
            )
            return AiAnalysisResult(text = analysis, isPlaceholder = false)
        }

        // Local mode placeholder when Firebase AI Logic is not enabled
        delay(350)
        val onChute = liveFrame?.totalCount ?: 0
        val sessionTotal = activeBatch?.countedTotal ?: 0
        val target = activeBatch?.targetCount ?: 100
        val fps = liveFrame?.fps ?: 0.0
        val conf = liveFrame?.avgConfidence ?: 0.0

        val sampleText = buildString {
            appendLine("[Respons Contoh — Fitur AI Lokal Memerlukan Firebase AI Logic]")
            appendLine()
            appendLine("Ringkasan Telemetri Saat Ini:")
            appendLine("• DOC terlihat di prosotan: $onChute ekor")
            if (activeBatch != null) {
                appendLine("• Sesi aktif (${activeBatch.batchCode}): $sessionTotal / $target ekor")
            } else {
                appendLine("• Belum ada sesi DOC aktif.")
            }
            val safeFps = if (fps.isFinite()) fps else 0.0
            val safeConf = if (conf.isFinite()) conf else 0.0
            appendLine("• Kecepatan kamera: ${"%.1f".format(java.util.Locale.US, safeFps)} FPS · Akurasi rata-rata: ${"%.1f".format(java.util.Locale.US, safeConf)}%")
            appendLine()
            append("Untuk analisis Gemini langsung di mode lokal, aktifkan Firebase AI Logic atau hubungkan ke server Node-RED dengan GEMINI_API_KEY aktif.")
        }
        return AiAnalysisResult(text = sampleText, isPlaceholder = true)
    }
}
