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
// The bridge registers its natives via JNI_OnLoad + RegisterNatives, so the consuming
// app's Kotlin class can live in any package (System.loadLibrary("flowvid_libdovi")).
//
// SCAFFOLD: the NAL-walk below is intentionally minimal and mirrors the structure of
// FlowVidTV's own HevcDvRpuStripper (strip path). Reconcile the exact libdovi parse
// entry points (dovi_parse_unspec62_nalu vs dovi_parse_rpu) against the pinned
// rpu_parser.h on first build. Verified only after a CI run + a device test.

#include <jni.h>
#include <android/log.h>
#include <cstring>
#include <cstdint>
#include <vector>

#define LOG_TAG "FlowVidLibDovi"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

#if DOVI_REAL_LINKED
#include <libdovi/rpu_parser.h>
#endif

namespace {

constexpr int NAL_TYPE_DV_RPU = 62;   // Dolby Vision RPU
constexpr int NAL_TYPE_DV_EL = 63;    // Dolby Vision enhancement layer (P7, layer 0 single-track)
constexpr int NAL_FORMAT_LENGTH_DELIMITED = 1;
constexpr int NAL_FORMAT_ANNEX_B = 0;

int nalTypeAt(const uint8_t* p) { return (p[0] >> 1) & 0x3F; }

// Convert one RPU NAL payload (raw RPU bytes, no NAL header) to Profile 8.1.
// Returns the number of bytes written to out, or 0 on failure.
int convertRpuPayload(const uint8_t* rpu, size_t rpuLen, uint8_t* out, size_t outCap, int mode) {
#if DOVI_REAL_LINKED
    if (rpu == nullptr || rpuLen == 0 || out == nullptr) return 0;
    // Parse (try both entry points; a steady stream caches which one succeeds).
    DoviRpuOpaque* parsed = dovi_parse_unspec62_nalu(rpu, rpuLen);
    if (parsed == nullptr || dovi_has_error(parsed, nullptr)) {
        if (parsed != nullptr) dovi_rpu_free(parsed);
        parsed = dovi_parse_rpu(rpu, rpuLen);
        if (parsed == nullptr || dovi_has_error(parsed, nullptr)) {
            if (parsed != nullptr) dovi_rpu_free(parsed);
            return 0;
        }
    }
    if (dovi_convert_rpu_with_mode(parsed, static_cast<uint8_t>(mode)) < 0) {
        dovi_rpu_free(parsed);
        return 0;
    }
    const DoviData* outData = dovi_write_unspec62_nalu(parsed);
    size_t len = outData ? outData->len : 0;
    if (len == 0 || len > outCap) {
        if (outData) dovi_data_free(outData);
        dovi_rpu_free(parsed);
        return 0;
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
    if (sample == nullptr || sampleLen <= 0 || out == nullptr || outCap < sampleLen) return 0;

    if (nalFormat == NAL_FORMAT_LENGTH_DELIMITED) {
        std::vector<uint8_t> rewritten;
        rewritten.reserve(sampleLen + 64);
        int pos = 0;
        bool changed = false;
        while (pos + nalLengthFieldLength <= sampleLen) {
            uint32_t nalSize = 0;
            for (int i = 0; i < nalLengthFieldLength; ++i) {
                nalSize = (nalSize << 8) | sample[pos + i];
            }
            int nalStart = pos + nalLengthFieldLength;
            if (nalSize == 0 || nalStart + static_cast<int>(nalSize) > sampleLen) return 0;
            int type = nalTypeAt(sample + nalStart);
            int layerId = 0; // (nuh_layer_id) — derive from bytes 1-2 if needed
            if (type == NAL_TYPE_DV_RPU && convertDovi && !stripDoviRpu) {
                int w = convertRpuPayload(sample + nalStart, nalSize, out + rewritten.size(),
                                          outCap - static_cast<int>(rewritten.size()), doviMode);
                if (w <= 0) return 0; // conversion failed -> fall back (app retries strip/mpv)
                changed = true;
            } else if (type == NAL_TYPE_DV_EL || (type == NAL_TYPE_DV_RPU && stripDoviRpu) || layerId > 0) {
                changed = true; // drop EL / RPU
            } else {
                for (int i = nalLengthFieldLength - 1; i >= 0; --i) {
                    rewritten.push_back(static_cast<uint8_t>((nalSize >> (i * 8)) & 0xFF));
                }
                rewritten.insert(rewritten.end(), sample + nalStart, sample + nalStart + nalSize);
            }
            pos = nalStart + static_cast<int>(nalSize);
        }
        if (!changed) return -1;
        std::memcpy(out, rewritten.data(), rewritten.size());
        return static_cast<int>(rewritten.size());
    }

    // Annex-B: find start codes, drop/convert the same NAL types, copy the rest.
    (void)layerId;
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
    if (payload == nullptr) return nullptr;
    const jsize len = env->GetArrayLength(payload);
    std::vector<uint8_t> in(static_cast<size_t>(len));
    env->GetByteArrayRegion(payload, 0, len, reinterpret_cast<jbyte*>(in.data()));
    std::vector<uint8_t> out(len + 256);
    int w = convertRpuPayload(in.data(), in.size(), out.data(), out.size(), mode);
    if (w <= 0) return nullptr;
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
    if (sample == nullptr || outBuffer == nullptr || sampleLen <= 0) return 0;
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
    return w;
}

// Register natives so the app's Kotlin class can live in any package.
static const JNINativeMethod kMethods[] = {
    {"nativeBridgeAvailable", "()Z",
     reinterpret_cast<void*>(&Java_com_flowvid_libdovi_DoviBridge_nativeBridgeAvailable)},
    {"nativeConvertDv7RpuToDv81", "([BI)[B",
     reinterpret_cast<void*>(&Java_com_flowvid_libdovi_DoviBridge_nativeConvertDv7RpuToDv81)},
    {"nativeProcessVideoSample",
     "([BIIII[BZIZ)[I",
     reinterpret_cast<void*>(&Java_com_flowvid_libdovi_DoviBridge_nativeProcessVideoSample)},
};

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass cls = env->FindClass("com/flowvid/libdovi/DoviBridge");
    if (cls == nullptr) return JNI_ERR;
    if (env->RegisterNatives(cls, kMethods, sizeof(kMethods) / sizeof(kMethods[0])) < 0) {
        return JNI_ERR;
    }
    env->DeleteLocalRef(cls);
    LOGI("flowvid_libdovi loaded (real=%d)", DOVI_REAL_LINKED);
    return JNI_VERSION_1_6;
}
