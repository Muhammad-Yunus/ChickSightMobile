package com.example.data

import androidx.annotation.OptIn
import androidx.media3.common.util.UnstableApi
import androidx.media3.container.NalUnitUtil
import java.io.ByteArrayOutputStream

/**
 * Validates and repairs H.264 `sprop-parameter-sets` inside RTSP SDP `a=fmtp:` lines
 * before AndroidX Media3 parses them.
 *
 * Embedded cameras (including CViTek SG2002 / reCamera `sscma-node`) occasionally emit
 * truncated or non-standard VUI bytes in the SDP SPS, causing an uncaught
 * `IllegalStateException` in `ParsableNalUnitBitArray.assertValidOffset` on Media3's
 * RTSP playback HandlerThread (force close). Replacing only invalid/unparseable SPS
 * entries with a spec-compliant placeholder (matching the camera's profile/level) lets
 * Media3 start cleanly and immediately adopt the camera's real in-band SPS/PPS frames.
 */
object H264SdpSanitizer {

    // Minimal valid PPS (NAL type 8): pps_id=0, sps_id=0, CAVLC, trailing stop bit
    private val FALLBACK_PPS = byteArrayOf(0x68, 0xCE.toByte(), 0x3C, 0x80.toByte())

    data class SpropResult(
        val spropValue: String,
        val patched: Boolean,
        val reason: String? = null,
    )

    fun sanitizeFmtpLine(line: String): Pair<String, String?> {
        val colonIdx = line.indexOf(':')
        if (colonIdx < 0) return line to null
        val prefix = line.substring(0, colonIdx + 1)
        val body = line.substring(colonIdx + 1).trim()
        val firstSpace = body.indexOf(' ')
        if (firstSpace < 0) return line to null
        val pt = body.substring(0, firstSpace)
        val paramsRaw = body.substring(firstSpace + 1).trim()
        if (paramsRaw.isEmpty()) return line to null

        val parts = paramsRaw.split(";").map { it.trim() }.filter { it.isNotEmpty() }.toMutableList()
        val spropIdx = parts.indexOfFirst { it.startsWith("sprop-parameter-sets=", ignoreCase = true) }
        if (spropIdx < 0) return line to null

        val origValue = parts[spropIdx].substringAfter("=").trim()
        val checked = validateOrRepairSprop(origValue)
        if (!checked.patched) {
            return line to null
        }

        parts[spropIdx] = "sprop-parameter-sets=${checked.spropValue}"
        return "$prefix$pt ${parts.joinToString("; ")}" to checked.reason
    }

    fun buildFallbackSpropValue(
        profileIdc: Int = 66,
        constraintFlags: Int = 0xE0,
        levelIdc: Int = 40,
        width: Int = 1920,
        height: Int = 1080,
        preservePpsB64: String? = null,
    ): String {
        val sps = buildMinimalSps(
            profileIdc = profileIdc,
            constraintFlags = constraintFlags,
            levelIdc = levelIdc,
            width = width,
            height = height,
        )
        val spsB64 = encodeBase64(sps)
        val ppsB64 = preservePpsB64?.takeIf { it.isNotBlank() } ?: encodeBase64(FALLBACK_PPS)
        return "$spsB64,$ppsB64"
    }

    @OptIn(UnstableApi::class)
    internal fun validateOrRepairSprop(rawSprop: String): SpropResult {
        val tokens = rawSprop.split(",").map { it.trim() }.filter { it.isNotEmpty() }
        if (tokens.size < 2) {
            val fallback = buildFallbackSpropValue()
            return SpropResult(fallback, patched = true, reason = "sprop-parameter-sets missing SPS/PPS")
        }

        val rawSps = decodeBase64(tokens[0])?.let(::stripAnnexBStartCode)
        val rawPps = decodeBase64(tokens[1])?.let(::stripAnnexBStartCode)
        val validPpsB64 = if (rawPps != null && rawPps.isNotEmpty() && (rawPps[0].toInt() and 0x1F) == 8) {
            tokens[1]
        } else {
            null
        }
        if (rawSps == null || rawSps.size < 4 || rawPps == null || rawPps.isEmpty()) {
            val fallback = buildFallbackSpropValue(preservePpsB64 = validPpsB64)
            return SpropResult(fallback, patched = true, reason = "sprop-parameter-sets invalid base64/length")
        }

        val nalType = rawSps[0].toInt() and 0x1F
        var parseErr: String? = null
        val parseOk = if (nalType == 7) {
            try {
                // withStart = [0, 0, 0, 1, 0x67, profile_idc, constraint, level_idc, ...]
                // NalUnitUtil.parseSpsNalUnit reads starting at nalOffset + 1, so nalOffset MUST be 4 (0x67).
                val withStart = ByteArray(4 + rawSps.size)
                withStart[3] = 1
                System.arraycopy(rawSps, 0, withStart, 4, rawSps.size)
                val parsed = NalUnitUtil.parseSpsNalUnit(withStart, 4, withStart.size)
                val ok = parsed.width in 16..7680 && parsed.height in 16..4320
                if (!ok) parseErr = "badSize=${parsed.width}x${parsed.height}"
                ok
            } catch (t: Throwable) {
                parseErr = "${t::class.java.simpleName}:${t.message ?: ""}"
                false
            }
        } else {
            parseErr = "notSps($nalType)"
            false
        }

        if (parseOk) {
            return SpropResult(rawSprop, patched = false)
        }

        // 1. Best fix: strip only the truncated VUI section while preserving EVERY real SPS header bit
        //    (log2_max_frame_num_minus4, pic_order_cnt_type, max_num_ref_frames, crop, profile, level).
        //    This prevents slice-header bit-shift corruption on strict hardware decoders (e.g. c2.mtk.avc.decoder)
        //    when cameras like reCamera/LIVE555 truncate sprop-parameter-sets at the first 0x00 byte.
        val spsHex = rawSps.take(32).joinToString("") { "%02x".format(it) }
        val ppsHex = rawPps.take(16).joinToString("") { "%02x".format(it) }
        if (nalType == 7) {
            val vuiStripped = stripVuiFromSps(rawSps)
            if (vuiStripped != null && isValidSpsWithMedia3(vuiStripped)) {
                val ppsB64 = validPpsB64 ?: encodeBase64(FALLBACK_PPS)
                val fixedSprop = "${encodeBase64(vuiStripped)},$ppsB64"
                val fixedHex = vuiStripped.joinToString("") { "%02x".format(it) }
                return SpropResult(
                    spropValue = fixedSprop,
                    patched = true,
                    reason = "stripped truncated VUI from real H264 SPS (len=${rawSps.size}->${vuiStripped.size}, keptPps=${validPpsB64 != null}, err=$parseErr, in=$spsHex, out=$fixedHex, pps=$ppsHex)",
                )
            }
        }

        // 2. Fallback only if the SPS itself was truncated before vui_parameters_present_flag
        val origProfile = rawSps[1].toInt() and 0xFF
        val origConstraint = rawSps[2].toInt() and 0xFF
        val origLevel = rawSps[3].toInt() and 0xFF
        val profile = if (origProfile in SUPPORTED_PROFILES) origProfile else 66
        val constraint = if (origProfile in SUPPORTED_PROFILES) origConstraint else 0xE0
        val level = if (origLevel in 10..52) origLevel else 40

        val fallback = buildFallbackSpropValue(
            profileIdc = profile,
            constraintFlags = constraint,
            levelIdc = level,
            width = 1920,
            height = 1080,
            preservePpsB64 = validPpsB64,
        )
        return SpropResult(
            spropValue = fallback,
            patched = true,
            reason = "repaired H264 SPS fallback (len=${rawSps.size}, nal=$nalType, prof=$profile, lvl=$level, keptPps=${validPpsB64 != null}, err=$parseErr, sps=$spsHex, pps=$ppsHex)",
        )
    }

    @OptIn(UnstableApi::class)
    internal fun isValidSpsWithMedia3(spsNal: ByteArray): Boolean {
        if (spsNal.size < 4 || (spsNal[0].toInt() and 0x1F) != 7) return false
        return try {
            val withStart = ByteArray(4 + spsNal.size)
            withStart[3] = 1
            System.arraycopy(spsNal, 0, withStart, 4, spsNal.size)
            val parsed = NalUnitUtil.parseSpsNalUnit(withStart, 4, withStart.size)
            parsed.width in 16..7680 && parsed.height in 16..4320
        } catch (_: Throwable) {
            false
        }
    }

    /**
     * Parses an H.264 SPS NAL unit (without Annex-B start code) up through `frame_cropping_flag`,
     * preserves all exact header bits verbatim, sets `vui_parameters_present_flag = 0`, and
     * re-encodes with clean trailing stop bits and emulation prevention bytes.
     * Returns null if the SPS is truncated before `vui_parameters_present_flag` or contains
     * unsupported scaling lists.
     */
    internal fun stripVuiFromSps(rawSps: ByteArray): ByteArray? {
        if (rawSps.size < 5 || (rawSps[0].toInt() and 0x1F) != 7) return null
        val rbspIn = removeEmulationPrevention(rawSps, startOffset = 1)
        val br = BitReader(rbspIn)

        val profileIdc = br.readBits(8) ?: return null
        br.readBits(8) ?: return null // constraint_set flags
        br.readBits(8) ?: return null // level_idc
        br.readUe() ?: return null // seq_parameter_set_id

        if (profileIdc in HIGH_PROFILES) {
            val chromaFormatIdc = br.readUe() ?: return null
            if (chromaFormatIdc == 3) {
                br.readBits(1) ?: return null // separate_colour_plane_flag
            }
            br.readUe() ?: return null // bit_depth_luma_minus8
            br.readUe() ?: return null // bit_depth_chroma_minus8
            br.readBits(1) ?: return null // qpprime_y_zero_transform_bypass_flag
            val seqScalingMatrixPresent = br.readBits(1) ?: return null
            if (seqScalingMatrixPresent == 1) {
                val count = if (chromaFormatIdc != 3) 8 else 12
                for (i in 0 until count) {
                    val present = br.readBits(1) ?: return null
                    if (present == 1) {
                        val sizeOfList = if (i < 6) 16 else 64
                        var lastScale = 8
                        var nextScale = 8
                        for (j in 0 until sizeOfList) {
                            if (nextScale != 0) {
                                val deltaScale = br.readSe() ?: return null
                                nextScale = (lastScale + deltaScale + 256) % 256
                            }
                            lastScale = if (nextScale == 0) lastScale else nextScale
                        }
                    }
                }
            }
        }

        br.readUe() ?: return null // log2_max_frame_num_minus4
        val pocType = br.readUe() ?: return null // pic_order_cnt_type
        when (pocType) {
            0 -> br.readUe() ?: return null // log2_max_pic_order_cnt_lsb_minus4
            1 -> {
                br.readBits(1) ?: return null // delta_pic_order_always_zero_flag
                br.readSe() ?: return null // offset_for_non_ref_pic
                br.readSe() ?: return null // offset_for_top_to_bottom_field
                val cycleLen = br.readUe() ?: return null
                if (cycleLen > 255) return null
                repeat(cycleLen) {
                    br.readSe() ?: return null
                }
            }
            2 -> Unit
            else -> return null
        }

        br.readUe() ?: return null // max_num_ref_frames
        br.readBits(1) ?: return null // gaps_in_frame_num_value_allowed_flag
        br.readUe() ?: return null // pic_width_in_mbs_minus1
        br.readUe() ?: return null // pic_height_in_map_units_minus1
        val frameMbsOnly = br.readBits(1) ?: return null
        if (frameMbsOnly == 0) {
            br.readBits(1) ?: return null // mb_adaptive_frame_field_flag
        }
        br.readBits(1) ?: return null // direct_8x8_inference_flag
        val frameCropping = br.readBits(1) ?: return null
        if (frameCropping == 1) {
            br.readUe() ?: return null // crop left
            br.readUe() ?: return null // crop right
            br.readUe() ?: return null // crop top
            br.readUe() ?: return null // crop bottom
        }

        val bitEndBeforeVui = br.bitPos
        if (bitEndBeforeVui <= 24) return null

        val bw = BitWriter()
        val copyReader = BitReader(rbspIn)
        for (i in 0 until bitEndBeforeVui) {
            val bit = copyReader.readBits(1) ?: return null
            bw.writeBits(bit, 1)
        }
        bw.writeBits(0, 1) // vui_parameters_present_flag = 0
        bw.writeTrailingBits()
        return addEmulationPrevention(nalHeader = rawSps[0].toInt() and 0xFF, rbsp = bw.toByteArray())
    }

    private fun removeEmulationPrevention(data: ByteArray, startOffset: Int): ByteArray {
        val out = ByteArrayOutputStream(data.size)
        var zeroCount = 0
        for (i in startOffset until data.size) {
            val v = data[i].toInt() and 0xFF
            if (zeroCount >= 2 && v == 0x03) {
                zeroCount = 0
                continue
            }
            out.write(v)
            zeroCount = if (v == 0) zeroCount + 1 else 0
        }
        return out.toByteArray()
    }

    internal fun buildMinimalSps(
        profileIdc: Int,
        constraintFlags: Int,
        levelIdc: Int,
        width: Int,
        height: Int,
    ): ByteArray {
        val bw = BitWriter()
        bw.writeBits(profileIdc, 8)
        bw.writeBits(constraintFlags, 8)
        bw.writeBits(levelIdc, 8)
        bw.writeUe(0) // seq_parameter_set_id

        if (profileIdc in HIGH_PROFILES) {
            bw.writeUe(1) // chroma_format_idc = 4:2:0
            bw.writeUe(0) // bit_depth_luma_minus8
            bw.writeUe(0) // bit_depth_chroma_minus8
            bw.writeBits(0, 1) // qpprime_y_zero_transform_bypass_flag
            bw.writeBits(0, 1) // seq_scaling_matrix_present_flag
        }

        bw.writeUe(0) // log2_max_frame_num_minus4 (4)
        bw.writeUe(0) // pic_order_cnt_type
        bw.writeUe(0) // log2_max_pic_order_cnt_lsb_minus4 (4)
        bw.writeUe(1) // max_num_ref_frames
        bw.writeBits(0, 1) // gaps_in_frame_num_value_allowed_flag

        val mbWidth = (width + 15) / 16
        val mbHeight = (height + 15) / 16
        bw.writeUe(mbWidth - 1) // pic_width_in_mbs_minus1
        bw.writeUe(mbHeight - 1) // pic_height_in_map_units_minus1

        bw.writeBits(1, 1) // frame_mbs_only_flag = 1
        bw.writeBits(1, 1) // direct_8x8_inference_flag = 1

        val cropRight = (mbWidth * 16 - width) / 2
        val cropBottom = (mbHeight * 16 - height) / 2
        if (cropRight > 0 || cropBottom > 0) {
            bw.writeBits(1, 1) // frame_cropping_flag = 1
            bw.writeUe(0) // left
            bw.writeUe(cropRight) // right
            bw.writeUe(0) // top
            bw.writeUe(cropBottom) // bottom
        } else {
            bw.writeBits(0, 1) // frame_cropping_flag = 0
        }

        bw.writeBits(0, 1) // vui_parameters_present_flag = 0 (avoid broken VUI bounds)
        bw.writeTrailingBits()

        val rbsp = bw.toByteArray()
        return addEmulationPrevention(nalHeader = 0x67, rbsp = rbsp)
    }

    private fun addEmulationPrevention(nalHeader: Int, rbsp: ByteArray): ByteArray {
        val out = ByteArrayOutputStream(rbsp.size + 8)
        out.write(nalHeader)
        var zeroCount = 0
        for (b in rbsp) {
            val v = b.toInt() and 0xFF
            if (zeroCount >= 2 && v <= 3) {
                out.write(0x03)
                zeroCount = 0
            }
            out.write(v)
            zeroCount = if (v == 0) zeroCount + 1 else 0
        }
        return out.toByteArray()
    }

    private fun stripAnnexBStartCode(bytes: ByteArray): ByteArray {
        return when {
            bytes.size >= 4 && bytes[0] == 0.toByte() && bytes[1] == 0.toByte() && bytes[2] == 0.toByte() && bytes[3] == 1.toByte() ->
                bytes.copyOfRange(4, bytes.size)
            bytes.size >= 3 && bytes[0] == 0.toByte() && bytes[1] == 0.toByte() && bytes[2] == 1.toByte() ->
                bytes.copyOfRange(3, bytes.size)
            else -> bytes
        }
    }

    private fun encodeBase64(data: ByteArray): String {
        val alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
        val sb = StringBuilder(((data.size + 2) / 3) * 4)
        var i = 0
        while (i < data.size) {
            val b0 = data[i].toInt() and 0xFF
            val b1 = if (i + 1 < data.size) data[i + 1].toInt() and 0xFF else 0
            val b2 = if (i + 2 < data.size) data[i + 2].toInt() and 0xFF else 0
            val triple = (b0 shl 16) or (b1 shl 8) or b2
            sb.append(alphabet[(triple ushr 18) and 0x3F])
            sb.append(alphabet[(triple ushr 12) and 0x3F])
            sb.append(if (i + 1 < data.size) alphabet[(triple ushr 6) and 0x3F] else '=')
            sb.append(if (i + 2 < data.size) alphabet[triple and 0x3F] else '=')
            i += 3
        }
        return sb.toString()
    }

    private fun decodeBase64(input: String): ByteArray? {
        val clean = input.filter { !it.isWhitespace() }
        if (clean.isEmpty()) return null
        val out = ByteArrayOutputStream((clean.length * 3) / 4)
        var acc = 0
        var bits = 0
        for (ch in clean) {
            if (ch == '=') break
            val v = when (ch) {
                in 'A'..'Z' -> ch - 'A'
                in 'a'..'z' -> ch - 'a' + 26
                in '0'..'9' -> ch - '0' + 52
                '+', '-' -> 62
                '/', '_' -> 63
                else -> return null
            }
            acc = (acc shl 6) or v
            bits += 6
            if (bits >= 8) {
                bits -= 8
                out.write((acc ushr bits) and 0xFF)
            }
        }
        return out.toByteArray()
    }

    private class BitReader(private val data: ByteArray) {
        var bitPos: Int = 0
            private set
        private val totalBits: Int = data.size * 8

        fun readBits(count: Int): Int? {
            if (count < 0 || bitPos + count > totalBits) return null
            var result = 0
            repeat(count) {
                val byteIdx = bitPos ushr 3
                val bitIdx = 7 - (bitPos and 7)
                val bit = (data[byteIdx].toInt() ushr bitIdx) and 1
                result = (result shl 1) or bit
                bitPos++
            }
            return result
        }

        fun readUe(): Int? {
            var zeros = 0
            while (true) {
                val bit = readBits(1) ?: return null
                if (bit == 1) break
                zeros++
                if (zeros > 31) return null
            }
            if (zeros == 0) return 0
            val suffix = readBits(zeros) ?: return null
            return ((1 shl zeros) - 1) + suffix
        }

        fun readSe(): Int? {
            val ue = readUe() ?: return null
            return if ((ue and 1) == 1) (ue + 1) ushr 1 else -(ue ushr 1)
        }
    }

    private class BitWriter {
        private val out = ByteArrayOutputStream()
        private var currentByte = 0
        private var bitsInByte = 0

        fun writeBits(value: Int, count: Int) {
            for (i in count - 1 downTo 0) {
                val bit = (value ushr i) and 1
                currentByte = (currentByte shl 1) or bit
                bitsInByte++
                if (bitsInByte == 8) {
                    out.write(currentByte)
                    currentByte = 0
                    bitsInByte = 0
                }
            }
        }

        fun writeUe(value: Int) {
            val codeNum = value + 1
            val bitLen = 32 - Integer.numberOfLeadingZeros(codeNum)
            writeBits(0, bitLen - 1)
            writeBits(codeNum, bitLen)
        }

        fun writeTrailingBits() {
            writeBits(1, 1)
            if (bitsInByte > 0) {
                writeBits(0, 8 - bitsInByte)
            }
        }

        fun toByteArray(): ByteArray = out.toByteArray()
    }

    private val HIGH_PROFILES = setOf(100, 110, 122, 244, 44, 83, 86, 118, 128, 138, 139, 134, 135)
    private val SUPPORTED_PROFILES = HIGH_PROFILES + setOf(66, 77, 88)
}
