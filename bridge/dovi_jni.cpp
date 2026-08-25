// FlowVid JNI bridge for libdovi — Dolby Vision Profile 7 -> 8.1 RPU conversion.
//
// OUR OWN implementation (no code from NuvioTV/NuvioMobile — that app is GPL-3.0).
// Calls the public C API of libdovi (quietvoid, MIT) whose declarations live in
// <libdovi>/rpu_parser.h (SPDX-License-Identifier: MIT).
//
// Responsibilities:
//   - drop the DV enhancement layer NAL units (HEVC NAL type 63, or layer id > 0),
//   - parse the RPU NAL (HEVC NAL type 62) and rewrite it to Profile 8.1
//     via dovi_convert_rpu_with_mode / dovi_write_unspec62_nalu,
//   - never touch the base-layer bytes (no re-encode).
//
// Native methods use name-based JNI exports for com.flowvid.libdovi.DoviBridge. This avoids
// class-loader lookup in JNI_OnLoad and is shared by the Android and Android TV clients.

#include <jni.h>
#include <android/log.h>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

#define LOG_TAG "FlowVidLibDovi"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

#if DOVI_REAL_LINKED
#include <libdovi/rpu_parser.h>
#endif

namespace {

// Throttled logging for hot paths: returns true (and bumps the counter) for the first `limit`
// occurrences, then stays quiet so a per-frame loop cannot flood logcat.
inline bool logOnce(size_t& counter, size_t limit) {
    if (counter < limit) {
        ++counter;
        return true;
    }
    return false;
}

constexpr int NAL_TYPE_DV_RPU = 62;   // Dolby Vision RPU
constexpr int NAL_TYPE_DV_EL = 63;    // Dolby Vision enhancement layer (P7, layer 0 single-track)
constexpr int NAL_FORMAT_LENGTH_DELIMITED = 1;
constexpr int NAL_FORMAT_ANNEX_B = 0;

int nalTypeAt(const uint8_t* p) { return (p[0] >> 1) & 0x3F; }

// Convert one complete RPU NAL (including its HEVC NAL header) to Profile 8.1.
// Returns the number of bytes written to out, or 0 on failure.
int convertRpuPayload(const uint8_t* rpu, size_t rpuLen, uint8_t* out, size_t outCap, int mode) {
#if DOVI_REAL_LINKED
    if (rpu == nullptr || rpuLen == 0 || out == nullptr) {
        LOGW("convertRpuPayload: bad input rpu=%p len=%zu out=%p cap=%zu", (void*)rpu, rpuLen, (void*)out, outCap);
        return 0;
    }
    static size_t s_failLogs = 0;
    // Parse (try both entry points; a steady stream caches which one succeeds).
    // NOTE: libdovi returns a non-null opaque even on parse failure — the error is stored in the
    // opaque and read via dovi_rpu_get_error() (there is no dovi_has_error in the C API).
    DoviRpuOpaque* parsed = dovi_parse_unspec62_nalu(rpu, rpuLen);
    if (parsed == nullptr || dovi_rpu_get_error(parsed) != nullptr) {
        const char* firstError = (parsed != nullptr) ? dovi_rpu_get_error(parsed) : nullptr;
        const std::string firstErrorCopy = firstError != nullptr ? firstError : "null";
        if (parsed != nullptr) dovi_rpu_free(parsed);
        parsed = dovi_parse_rpu(rpu, rpuLen);
        if (parsed == nullptr || dovi_rpu_get_error(parsed) != nullptr) {
            if (logOnce(s_failLogs, 5)) {
                LOGW("convertRpuPayload: parse failed len=%zu unspec62_err=%s rpu_err=%s",
                     rpuLen, firstErrorCopy.c_str(),
                     (parsed != nullptr && dovi_rpu_get_error(parsed)) ? dovi_rpu_get_error(parsed) : "null");
            }
            if (parsed != nullptr) dovi_rpu_free(parsed);
            return 0;
        }
    }
    if (dovi_convert_rpu_with_mode(parsed, static_cast<uint8_t>(mode)) < 0) {
        if (logOnce(s_failLogs, 5)) {
            LOGW("convertRpuPayload: convert mode=%d failed: %s", mode,
                 dovi_rpu_get_error(parsed) ? dovi_rpu_get_error(parsed) : "unknown");
        }
        dovi_rpu_free(parsed);
        return 0;
    }
    const DoviData* outData = dovi_write_unspec62_nalu(parsed);
    size_t len = outData ? outData->len : 0;
    if (len == 0 || len > outCap) {
        if (logOnce(s_failLogs, 5)) {
            LOGW("convertRpuPayload: write len=%zu outCap=%zu err=%s", len, outCap,
                 dovi_rpu_get_error(parsed) ? dovi_rpu_get_error(parsed) : "unknown");
        }
        if (outData) dovi_data_free(outData);
        dovi_rpu_free(parsed);
        return 0;
    }
    static size_t s_successLogs = 0;
    if (logOnce(s_successLogs, 3)) {
        LOGI("convertRpuPayload: mode=%d in=%zu -> out=%zu", mode, rpuLen, len);
    }
    std::memcpy(out, outData->data, len);
    dovi_data_free(outData);
    dovi_rpu_free(parsed);
    return static_cast<int>(len);
#else
    (void)rpu; (void)rpuLen; (void)out; (void)outCap; (void)mode;
    return 0;
#endif
}

// Process one video sample (Annex-B or length-delimited NAL framing):
//   - stripDoviRpu  -> drop RPU + EL NALs (the existing "strip to HDR10" path)
//   - convertDovi   -> drop EL NALs, convert RPU to 8.1
// Writes the rewritten sample to outBuffer; returns bytes written, or -1 on a
// sample that needs no rewrite, or 0 on an unrecoverable failure (app falls back).
int processSample(const uint8_t* sample, int sampleLen, int nalFormat,
                  int nalLengthFieldLength, uint8_t* out, int outCap,
                  bool convertDovi, int doviMode, bool stripDoviRpu) {
    if (sample == nullptr || sampleLen <= 0 || out == nullptr || outCap < sampleLen) {
        LOGW("processSample: bad input sample=%p len=%d out=%p cap=%d", (void*)sample, sampleLen, (void*)out, outCap);
        return 0;
    }
    if (nalFormat != NAL_FORMAT_LENGTH_DELIMITED && nalFormat != NAL_FORMAT_ANNEX_B) {
        LOGW("processSample: unknown nalFormat=%d", nalFormat);
        return 0;
    }

    if (nalFormat == NAL_FORMAT_LENGTH_DELIMITED) {
        if (nalLengthFieldLength < 1 || nalLengthFieldLength > 4) {
            LOGW("processSample: invalid NAL length field=%d", nalLengthFieldLength);
            return 0;
        }
        std::vector<uint8_t> rewritten;
        rewritten.reserve(sampleLen + 64);
        int pos = 0;
        bool changed = false;
        int convertedCount = 0;
        int droppedCount = 0;
        while (pos + nalLengthFieldLength <= sampleLen) {
            uint32_t nalSize = 0;
            for (int i = 0; i < nalLengthFieldLength; ++i) {
                nalSize = (nalSize << 8) | sample[pos + i];
            }
            int nalStart = pos + nalLengthFieldLength;
            if (nalSize == 0 || nalStart + static_cast<int>(nalSize) > sampleLen) {
                LOGW("processSample: malformed NAL pos=%d size=%u sampleLen=%d", pos, nalSize, sampleLen);
                return 0;
            }
            int type = nalTypeAt(sample + nalStart);
            // nuh_layer_id (6 bits): layer_id bit 5 lives in header byte0's bit0; bits 4..0 are the
            // top 5 bits of header byte1. EL NALs (layer_id > 0) must be dropped for P7 -> 8.1.
            int layerId = (nalSize >= 2)
                ? (((sample[nalStart] & 0x01) << 5) | ((sample[nalStart + 1] >> 3) & 0x1F))
                : 0;
            if (type == NAL_TYPE_DV_RPU && convertDovi && !stripDoviRpu) {
                if (rewritten.size() + static_cast<size_t>(nalLengthFieldLength) >= static_cast<size_t>(outCap)) {
                    LOGW("processSample: no output space for converted RPU prefix");
                    return 0;
                }
                const size_t convertedCap = static_cast<size_t>(outCap) - rewritten.size() - nalLengthFieldLength;
                std::vector<uint8_t> converted(convertedCap);
                int w = convertRpuPayload(sample + nalStart, nalSize, converted.data(), converted.size(), doviMode);
                if (w <= 0) {
                    // Conversion failed -> fall back (app retries strip/mpv).
                    LOGW("processSample: RPU conversion failed len=%u (falling back)", nalSize);
                    return 0;
                }
                // Re-prefix the rewritten NAL with its length (AVCC framing).
                for (int i = nalLengthFieldLength - 1; i >= 0; --i) {
                    rewritten.push_back(static_cast<uint8_t>((w >> (i * 8)) & 0xFF));
                }
                rewritten.insert(rewritten.end(), converted.begin(), converted.begin() + w);
                ++convertedCount;
                changed = true;
            } else if (type == NAL_TYPE_DV_EL || (type == NAL_TYPE_DV_RPU && stripDoviRpu) || layerId > 0) {
                ++droppedCount;
                changed = true; // drop EL / RPU
            } else {
                if (rewritten.size() + static_cast<size_t>(nalLengthFieldLength) + nalSize > static_cast<size_t>(outCap)) {
                    LOGW("processSample: output capacity exceeded while copying NAL");
                    return 0;
                }
                for (int i = nalLengthFieldLength - 1; i >= 0; --i) {
                    rewritten.push_back(static_cast<uint8_t>((nalSize >> (i * 8)) & 0xFF));
                }
                rewritten.insert(rewritten.end(), sample + nalStart, sample + nalStart + nalSize);
            }
            pos = nalStart + static_cast<int>(nalSize);
        }
        if (pos != sampleLen) {
            LOGW("processSample: trailing malformed bytes pos=%d sampleLen=%d", pos, sampleLen);
            return 0;
        }
        if (!changed) return -1;
        static size_t s_logs = 0;
        if (logOnce(s_logs, 3)) {
            LOGI("processSample: len=%d -> %zu (converted=%d dropped=%d convertDovi=%d strip=%d mode=%d)",
                 sampleLen, rewritten.size(), convertedCount, droppedCount, convertDovi ? 1 : 0,
                 stripDoviRpu ? 1 : 0, doviMode);
        }
        if (rewritten.size() > static_cast<size_t>(outCap)) return 0;
        std::memcpy(out, rewritten.data(), rewritten.size());
        return static_cast<int>(rewritten.size());
    }

    // Annex-B: find start codes, drop/convert the same NAL types, copy the rest.
    LOGW("processSample: Annex-B framing not implemented yet (len=%d)", sampleLen);
    return 0; // SCAFFOLD: Annex-B walk mirrors the length-delimited path (see FlowVid's stripper).
}

}  // namespace

// ---- JNI ----

extern "C" JNIEXPORT jboolean JNICALL
Java_com_flowvid_libdovi_DoviBridge_nativeBridgeAvailable(JNIEnv*, jobject) {
#if DOVI_REAL_LINKED
    return JNI_TRUE;
#else
    return JNI_FALSE;
#endif
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_com_flowvid_libdovi_DoviBridge_nativeConvertDv7RpuToDv81(JNIEnv* env, jobject,
                                                               jbyteArray payload, jint mode) {
#if DOVI_REAL_LINKED
    if (payload == nullptr) {
        LOGW("nativeConvertDv7RpuToDv81: null payload");
        return nullptr;
    }
    const jsize len = env->GetArrayLength(payload);
    static size_t s_logs = 0;
    if (logOnce(s_logs, 5)) {
        LOGI("nativeConvertDv7RpuToDv81: payload len=%d mode=%d", (int)len, (int)mode);
    }
    std::vector<uint8_t> in(static_cast<size_t>(len));
    env->GetByteArrayRegion(payload, 0, len, reinterpret_cast<jbyte*>(in.data()));
    std::vector<uint8_t> out(len + 256);
    int w = convertRpuPayload(in.data(), in.size(), out.data(), out.size(), mode);
    if (w <= 0) {
        static size_t s_failLogs = 0;
        if (logOnce(s_failLogs, 5)) {
            LOGW("nativeConvertDv7RpuToDv81: conversion failed (len=%d)", (int)len);
        }
        return nullptr;
    }
    jbyteArray result = env->NewByteArray(w);
    if (result == nullptr) return nullptr;
    env->SetByteArrayRegion(result, 0, w, reinterpret_cast<const jbyte*>(out.data()));
    return result;
#else
    (void)env; (void)payload; (void)mode;
    return nullptr;
#endif
}

// Per-frame hot path: rewrite a video sample in place into a reusable Java buffer.
// Returns bytes written (>0), -1 (no rewrite needed), or 0 (failure -> fall back).
extern "C" JNIEXPORT jint JNICALL
Java_com_flowvid_libdovi_DoviBridge_nativeProcessVideoSample(
    JNIEnv* env, jobject, jbyteArray sample, jint sampleLen, jint nalFormat,
    jint nalLengthFieldLength, jbyteArray outBuffer, jboolean convertDovi,
    jint doviMode, jboolean stripDoviRpu) {
    if (sample == nullptr || outBuffer == nullptr || sampleLen <= 0) {
        LOGW("nativeProcessVideoSample: bad input sample=%p out=%p len=%d", (void*)sample, (void*)outBuffer, (int)sampleLen);
        return 0;
    }
    const jsize inputSize = env->GetArrayLength(sample);
    if (sampleLen > inputSize) {
        LOGW("nativeProcessVideoSample: sampleLen=%d exceeds Java array=%d", (int)sampleLen, (int)inputSize);
        return 0;
    }
    static size_t s_logs = 0;
    if (logOnce(s_logs, 5)) {
        LOGI("nativeProcessVideoSample: len=%d nalFormat=%d lenField=%d convert=%d mode=%d strip=%d",
             (int)sampleLen, (int)nalFormat, (int)nalLengthFieldLength,
             (int)(convertDovi == JNI_TRUE), (int)doviMode, (int)(stripDoviRpu == JNI_TRUE));
    }
    jsize cap = env->GetArrayLength(outBuffer);
    std::vector<uint8_t> in(static_cast<size_t>(sampleLen));
    env->GetByteArrayRegion(sample, 0, sampleLen, reinterpret_cast<jbyte*>(in.data()));
    std::vector<uint8_t> out(static_cast<size_t>(cap));
    int w = processSample(in.data(), sampleLen, nalFormat, nalLengthFieldLength,
                          out.data(), cap, convertDovi == JNI_TRUE, doviMode,
                          stripDoviRpu == JNI_TRUE);
    if (w > 0) {
        env->SetByteArrayRegion(outBuffer, 0, w, reinterpret_cast<const jbyte*>(out.data()));
    }
    static size_t s_retLogs = 0;
    if (logOnce(s_retLogs, 5)) {
        LOGI("nativeProcessVideoSample: -> %d", w);
    }
    return w;
}

// The three native methods are exported as `Java_com_flowvid_libdovi_DoviBridge_*` (defined above
// with `extern "C" JNIEXPORT`), so the JVM resolves them BY NAME on first call — no registration is
// required and JNI_OnLoad can stay a no-op.
//
// WHY (fixed 2026-08-06): this bridge previously did FindClass + RegisterNatives inside JNI_OnLoad.
// On some 32-bit Android TV builds (this TCL included — Android 12, armeabi-v7a only),
// FindClass("com/flowvid/libdovi/DoviBridge") resolves against a classloader that cannot see the
// app class and returns null → JNI_OnLoad returns JNI_ERR → System.loadLibrary throws → the whole
// P7→8.1 converter stayed dead, so P7 streams fell back to mpv (HDR10) and that path could OOM.
// Name-based binding never touches FindClass and is the most basic, most reliable JNI mechanism.
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM*, void*) {
    LOGI("flowvid_libdovi loaded (name-based binding, real=%d)", DOVI_REAL_LINKED);
    return JNI_VERSION_1_6;
}
