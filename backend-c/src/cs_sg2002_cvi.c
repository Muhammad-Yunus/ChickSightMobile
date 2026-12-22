#include "cs_sg2002_cvi.h"

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL

#include "cs_crypto.h"
#include "cs_jpeg_sw.h"

#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct cs_sg2002_ctx {
    cs_config_t cfg;
    cs_model_meta_t meta;
    char labels[CS_MAX_CLASS_LABELS][33];
    int labels_count;

    void *preload_sos[24];
    int preload_count;

    void *cvikernel_so;
    void *sys_so;
    void *vpss_so;
    void *venc_so;
    void *cvi_so;
    void *tdl_so;

    bool vpss_ready;
    bool sys_ready;
    bool venc_ready;
    bool cvi_ready;
    bool tdl_ready;
    bool sw_jpeg_logged;
    bool first_frame_logged;
    bool first_infer_logged;
    uint64_t map_err_count;
    uint64_t infer_err_count;
    cs_sg2002_cam_t *cam;
    bool cam_tried;

    CVI_S32 (*vpss_get_chn_frame)(VPSS_GRP, VPSS_CHN, VIDEO_FRAME_INFO_S *, CVI_S32);
    CVI_S32 (*vpss_release_chn_frame)(VPSS_GRP, VPSS_CHN, const VIDEO_FRAME_INFO_S *);

    void *(*sys_mmap_cache)(CVI_U64, CVI_U32);
    void *(*sys_mmap)(CVI_U64, CVI_U32);
    CVI_S32 (*sys_munmap)(void *, CVI_U32);
    CVI_S32 (*sys_ion_invalidate)(CVI_U64, void *, CVI_U32);

    CVI_S32 (*venc_send_frame)(VENC_CHN, const VIDEO_FRAME_INFO_S *, CVI_S32);
    CVI_S32 (*venc_get_stream)(VENC_CHN, VENC_STREAM_S *, CVI_S32);
    CVI_S32 (*venc_release_stream)(VENC_CHN, VENC_STREAM_S *);

#if defined(CHICKSIGHT_HAS_CVIRUNTIME) && CHICKSIGHT_HAS_CVIRUNTIME
    CVI_RC (*cvi_register_model)(const char *, CVI_MODEL_HANDLE *);
    CVI_RC (*cvi_get_io_tensors)(CVI_MODEL_HANDLE, CVI_TENSOR **, int32_t *, CVI_TENSOR **, int32_t *);
    CVI_RC (*cvi_forward)(CVI_MODEL_HANDLE, CVI_TENSOR *, int32_t, CVI_TENSOR *, int32_t);
    CVI_RC (*cvi_cleanup_model)(CVI_MODEL_HANDLE);
    CVI_SHAPE (*cvi_tensor_shape)(CVI_TENSOR *);
    void *(*cvi_tensor_ptr)(CVI_TENSOR *);
    float (*cvi_tensor_qscale)(CVI_TENSOR *);

    CVI_MODEL_HANDLE cvi_model;
    CVI_TENSOR *cvi_inputs;
    CVI_TENSOR *cvi_outputs;
    int32_t cvi_in_num;
    int32_t cvi_out_num;
    bool cvi_model_loaded;
#endif

#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
    TDLHandle (*tdl_create_handle)(int32_t);
    int32_t (*tdl_destroy_handle)(TDLHandle);
    TDLImage (*tdl_wrap_frame)(void *, bool, bool);
    int32_t (*tdl_destroy_image)(TDLImage);
    int32_t (*tdl_open_model)(TDLHandle, TDLModel, const char *, const char *, int);
    int32_t (*tdl_close_model)(TDLHandle, TDLModel);
    int32_t (*tdl_set_threshold)(TDLHandle, TDLModel, float);
    int32_t (*tdl_detection)(TDLHandle, TDLModel, TDLImage, TDLObject *);
    int32_t (*tdl_tracking)(TDLHandle, uint64_t, TDLObject *, TDLTracker *);
    int32_t (*tdl_release_obj_meta)(TDLObject *);
    int32_t (*tdl_release_track_meta)(TDLTracker *);
    int32_t (*tdl_encode_frame_raw)(TDLHandle, TDLImage, int, uint8_t **, uint32_t *);

    TDLHandle tdl_handle;
    TDLHandle tdl_enc_handle;
    TDLModel tdl_model_id;
    bool tdl_model_loaded;
    double tdl_last_thresh;
#endif
};

static void *probe_so(const char *env_var, const char *lib_name, int flags,
                      char *found_path, size_t found_cap,
                      char *err_buf, size_t err_cap) {
    if (found_path && found_cap > 0) found_path[0] = '\0';
    if (err_buf && err_cap > 0) err_buf[0] = '\0';
    if (env_var) {
        const char *ov = getenv(env_var);
        if (ov && ov[0]) {
            (void)dlerror();
            void *h = dlopen(ov, flags);
            if (h) {
                if (found_path && found_cap > 0) cs_strlcpy(found_path, ov, found_cap);
                return h;
            }
            const char *e = dlerror();
            if (e && err_buf && err_cap > 0) cs_strlcpy(err_buf, e, err_cap);
        }
    }
    static const char *const dirs[] = {
        "/userdata/chicksight/lib",
        "/opt/chicksight/lib",
        "/mnt/system/lib",
        "/mnt/system/usr/lib",
        "/mnt/system/usr/lib/3rd",
        "/usr/lib",
        "/usr/local/lib"
    };
    char path[256];
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dirs[i], lib_name);
        (void)dlerror();
        void *h = dlopen(path, flags);
        if (h) {
            if (found_path && found_cap > 0) cs_strlcpy(found_path, path, found_cap);
            return h;
        }
        const char *e = dlerror();
        if (e && err_buf && err_cap > 0 && !strstr(e, "No such file")) {
            cs_strlcpy(err_buf, e, err_cap);
        }
    }
    (void)dlerror();
    void *h = dlopen(lib_name, flags);
    if (h) {
        if (found_path && found_cap > 0) cs_strlcpy(found_path, lib_name, found_cap);
    } else {
        const char *e = dlerror();
        if (e && err_buf && err_cap > 0 && !err_buf[0]) {
            cs_strlcpy(err_buf, e, err_cap);
        }
    }
    return h;
}

static void *resolve_sym(const cs_sg2002_ctx_t *ctx, void *primary, void *secondary, const char *sym) {
    void *fn = NULL;
    if (primary) {
        fn = dlsym(primary, sym);
        if (fn) return fn;
    }
    if (secondary && secondary != primary) {
        fn = dlsym(secondary, sym);
        if (fn) return fn;
    }
    if (ctx) {
        for (int i = 0; i < ctx->preload_count; i++) {
            if (ctx->preload_sos[i]) {
                fn = dlsym(ctx->preload_sos[i], sym);
                if (fn) return fn;
            }
        }
    }
    return NULL;
}

static bool map_cvi_tensor_fmt(CVI_FMT f, cs_tensor_fmt_t *out) {
    if (f == CVI_FMT_FP32) { *out = CS_TENSOR_FP32; return true; }
    if (f == CVI_FMT_INT8) { *out = CS_TENSOR_INT8; return true; }
    if (f == CVI_FMT_UINT8) { *out = CS_TENSOR_UINT8; return true; }
    if (f == CVI_FMT_BF16) { *out = CS_TENSOR_BF16; return true; }
    return false;
}

static int32_t get_cvi_zero_point(const CVI_TENSOR *t) {
#if defined(HAVE_CVI_TENSOR_ZERO_POINT) && HAVE_CVI_TENSOR_ZERO_POINT
    return t ? (int32_t)t->zero_point : 0;
#else
    (void)t;
    return 0;
#endif
}

#if defined(CHICKSIGHT_HAS_CVIRUNTIME) && CHICKSIGHT_HAS_CVIRUNTIME
static CVI_SHAPE get_cvi_shape(const cs_sg2002_ctx_t *ctx, CVI_TENSOR *t) {
#if defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    return ctx->cvi_tensor_shape(t);
#else
    (void)ctx;
    return CVI_NN_TensorShape(t);
#endif
}

static void *get_cvi_ptr(const cs_sg2002_ctx_t *ctx, CVI_TENSOR *t) {
#if defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    return ctx->cvi_tensor_ptr(t);
#else
    (void)ctx;
    return CVI_NN_TensorPtr(t);
#endif
}

static float get_cvi_qscale(const cs_sg2002_ctx_t *ctx, CVI_TENSOR *t) {
#if defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    return ctx->cvi_tensor_qscale(t);
#else
    (void)ctx;
    return CVI_NN_TensorQuantScale(t);
#endif
}
#endif

cs_sg2002_ctx_t *cs_sg2002_init(const cs_config_t *cfg,
                                const char labels[][33], int labels_count,
                                const cs_model_meta_t *meta) {
    cs_sg2002_ctx_t *ctx = (cs_sg2002_ctx_t *)calloc(1, sizeof(cs_sg2002_ctx_t));
    if (!ctx) return NULL;
    if (cfg) ctx->cfg = *cfg;
    if (meta) ctx->meta = *meta;
    if (labels && labels_count > 0) {
        int n = labels_count < CS_MAX_CLASS_LABELS ? labels_count : CS_MAX_CLASS_LABELS;
        for (int i = 0; i < n; i++) cs_strlcpy(ctx->labels[i], labels[i], 33);
        ctx->labels_count = n;
    }

#if defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    /* Preload foundational SG2002 libs globally in dependency order so MPI .so resolve cleanly */
    static const char *const preload_libs[] = {
        "libz.so.1", "libz.so", "libini.so", "libion.so",
        "libcvikernel.so", "libcvimath.so", "libcvi_sys.so", "libsys.so",
        "libmisc.so", "libae.so", "libawb.so", "libaf.so",
        "libisp_algo.so", "libisp.so", "libcvi_bin.so", "libcvi_bin_isp.so",
        "libvpu.so", "libvi.so", "libvo.so", "libgdc.so"
    };
    for (size_t i = 0; i < sizeof(preload_libs) / sizeof(preload_libs[0]) && ctx->preload_count < 24; i++) {
        void *h = probe_so(NULL, preload_libs[i], RTLD_LAZY | RTLD_GLOBAL, NULL, 0, NULL, 0);
        if (h) ctx->preload_sos[ctx->preload_count++] = h;
    }

    char dl_err[256], so_path[256];
    ctx->cvikernel_so = probe_so("CHICKSIGHT_CVIKERNEL_LIB", "libcvikernel.so",
                                 RTLD_LAZY | RTLD_GLOBAL, so_path, sizeof(so_path), dl_err, sizeof(dl_err));
    if (ctx->cvikernel_so) CS_LOGI("SG2002", "Loaded libcvikernel.so from %s", so_path);

    ctx->sys_so = probe_so("CHICKSIGHT_SYS_LIB", "libsys.so",
                           RTLD_LAZY | RTLD_GLOBAL, so_path, sizeof(so_path), dl_err, sizeof(dl_err));
    if (!ctx->sys_so) {
        ctx->sys_so = probe_so("CHICKSIGHT_SYS_LIB", "libcvi_sys.so",
                               RTLD_LAZY | RTLD_GLOBAL, so_path, sizeof(so_path), dl_err, sizeof(dl_err));
    }
    if (ctx->sys_so) {
        CS_LOGI("SG2002", "Loaded sys lib from %s", so_path);
    } else if (dl_err[0]) {
        CS_LOGW("SG2002", "dlopen libsys.so diagnostic: %s", dl_err);
    }

    ctx->vpss_so = probe_so("CHICKSIGHT_VPSS_LIB", "libvpss.so",
                            RTLD_LAZY | RTLD_GLOBAL, so_path, sizeof(so_path), dl_err, sizeof(dl_err));
    if (ctx->vpss_so) {
        CS_LOGI("SG2002", "Loaded libvpss.so from %s", so_path);
    } else if (dl_err[0]) {
        CS_LOGE("SG2002", "dlopen libvpss.so failed: %s", dl_err);
    }
    ctx->vpss_get_chn_frame = (CVI_S32 (*)(VPSS_GRP, VPSS_CHN, VIDEO_FRAME_INFO_S *, CVI_S32))
        resolve_sym(ctx, ctx->vpss_so, NULL, "CVI_VPSS_GetChnFrame");
    ctx->vpss_release_chn_frame = (CVI_S32 (*)(VPSS_GRP, VPSS_CHN, const VIDEO_FRAME_INFO_S *))
        resolve_sym(ctx, ctx->vpss_so, NULL, "CVI_VPSS_ReleaseChnFrame");
    ctx->vpss_ready = (ctx->vpss_get_chn_frame && ctx->vpss_release_chn_frame);
    if (ctx->vpss_so && !ctx->vpss_ready) {
        CS_LOGE("SG2002", "libvpss.so loaded but CVI_VPSS_GetChnFrame/ReleaseChnFrame missing");
    }

    ctx->sys_mmap_cache = (void *(*)(CVI_U64, CVI_U32))
        resolve_sym(ctx, ctx->sys_so, ctx->vpss_so, "CVI_SYS_MmapCache");
    ctx->sys_mmap = (void *(*)(CVI_U64, CVI_U32))
        resolve_sym(ctx, ctx->sys_so, ctx->vpss_so, "CVI_SYS_Mmap");
    ctx->sys_munmap = (CVI_S32 (*)(void *, CVI_U32))
        resolve_sym(ctx, ctx->sys_so, ctx->vpss_so, "CVI_SYS_Munmap");
    ctx->sys_ion_invalidate = (CVI_S32 (*)(CVI_U64, void *, CVI_U32))
        resolve_sym(ctx, ctx->sys_so, ctx->vpss_so, "CVI_SYS_IonInvalidateCache");
    ctx->sys_ready = ((ctx->sys_mmap_cache || ctx->sys_mmap) && ctx->sys_munmap);

    ctx->venc_so = probe_so("CHICKSIGHT_VENC_LIB", "libvenc.so",
                            RTLD_LAZY | RTLD_GLOBAL, so_path, sizeof(so_path), dl_err, sizeof(dl_err));
    if (!ctx->venc_so) {
        ctx->venc_so = probe_so("CHICKSIGHT_VENC_LIB", "libvpu.so",
                                RTLD_LAZY | RTLD_GLOBAL, so_path, sizeof(so_path), dl_err, sizeof(dl_err));
    }
    if (ctx->venc_so) {
        CS_LOGI("SG2002", "Loaded venc/vpu lib from %s", so_path);
    } else if (dl_err[0]) {
        CS_LOGD("SG2002", "dlopen libvenc.so diagnostic: %s", dl_err);
    }
    ctx->venc_send_frame = (CVI_S32 (*)(VENC_CHN, const VIDEO_FRAME_INFO_S *, CVI_S32))
        resolve_sym(ctx, ctx->venc_so, NULL, "CVI_VENC_SendFrame");
    ctx->venc_get_stream = (CVI_S32 (*)(VENC_CHN, VENC_STREAM_S *, CVI_S32))
        resolve_sym(ctx, ctx->venc_so, NULL, "CVI_VENC_GetStream");
    ctx->venc_release_stream = (CVI_S32 (*)(VENC_CHN, VENC_STREAM_S *))
        resolve_sym(ctx, ctx->venc_so, NULL, "CVI_VENC_ReleaseStream");
    ctx->venc_ready = (ctx->venc_send_frame && ctx->venc_get_stream && ctx->venc_release_stream);

#if defined(CHICKSIGHT_HAS_CVIRUNTIME) && CHICKSIGHT_HAS_CVIRUNTIME
    ctx->cvi_so = probe_so("CHICKSIGHT_CVIRUNTIME_LIB", "libcviruntime.so",
                           RTLD_LAZY | RTLD_GLOBAL, so_path, sizeof(so_path), dl_err, sizeof(dl_err));
    if (ctx->cvi_so) {
        CS_LOGI("SG2002", "Loaded libcviruntime.so from %s", so_path);
    } else if (dl_err[0]) {
        CS_LOGE("SG2002", "dlopen libcviruntime.so failed: %s", dl_err);
    }
    if (ctx->cvi_so) {
        ctx->cvi_register_model = (CVI_RC (*)(const char *, CVI_MODEL_HANDLE *))
            dlsym(ctx->cvi_so, "CVI_NN_RegisterModel");
        ctx->cvi_get_io_tensors = (CVI_RC (*)(CVI_MODEL_HANDLE, CVI_TENSOR **, int32_t *, CVI_TENSOR **, int32_t *))
            dlsym(ctx->cvi_so, "CVI_NN_GetInputOutputTensors");
        ctx->cvi_forward = (CVI_RC (*)(CVI_MODEL_HANDLE, CVI_TENSOR *, int32_t, CVI_TENSOR *, int32_t))
            dlsym(ctx->cvi_so, "CVI_NN_Forward");
        ctx->cvi_cleanup_model = (CVI_RC (*)(CVI_MODEL_HANDLE))
            dlsym(ctx->cvi_so, "CVI_NN_CleanupModel");
        ctx->cvi_tensor_shape = (CVI_SHAPE (*)(CVI_TENSOR *))
            dlsym(ctx->cvi_so, "CVI_NN_TensorShape");
        ctx->cvi_tensor_ptr = (void *(*)(CVI_TENSOR *))
            dlsym(ctx->cvi_so, "CVI_NN_TensorPtr");
        ctx->cvi_tensor_qscale = (float (*)(CVI_TENSOR *))
            dlsym(ctx->cvi_so, "CVI_NN_TensorQuantScale");
        ctx->cvi_ready = (ctx->cvi_register_model && ctx->cvi_get_io_tensors &&
                          ctx->cvi_forward && ctx->cvi_cleanup_model &&
                          ctx->cvi_tensor_shape && ctx->cvi_tensor_ptr &&
                          ctx->cvi_tensor_qscale);
        if (!ctx->cvi_ready) {
            CS_LOGE("SG2002", "libcviruntime.so missing required CVI_NN_* symbols");
        }
    }
#endif

#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
    ctx->tdl_so = probe_so("CHICKSIGHT_TDL_LIB", "libtdl_core.so",
                           RTLD_LAZY | RTLD_GLOBAL, so_path, sizeof(so_path), NULL, 0);
    if (ctx->tdl_so) {
        CS_LOGI("SG2002", "Loaded libtdl_core.so from %s", so_path);
        ctx->tdl_create_handle = (TDLHandle (*)(int32_t))dlsym(ctx->tdl_so, "TDL_CreateHandle");
        ctx->tdl_destroy_handle = (int32_t (*)(TDLHandle))dlsym(ctx->tdl_so, "TDL_DestroyHandle");
        ctx->tdl_wrap_frame = (TDLImage (*)(void *, bool, bool))dlsym(ctx->tdl_so, "TDL_WrapFrame");
        ctx->tdl_destroy_image = (int32_t (*)(TDLImage))dlsym(ctx->tdl_so, "TDL_DestroyImage");
        ctx->tdl_open_model = (int32_t (*)(TDLHandle, TDLModel, const char *, const char *, int))
            dlsym(ctx->tdl_so, "TDL_OpenModel");
        ctx->tdl_close_model = (int32_t (*)(TDLHandle, TDLModel))dlsym(ctx->tdl_so, "TDL_CloseModel");
        ctx->tdl_set_threshold = (int32_t (*)(TDLHandle, TDLModel, float))dlsym(ctx->tdl_so, "TDL_SetModelThreshold");
        ctx->tdl_detection = (int32_t (*)(TDLHandle, TDLModel, TDLImage, TDLObject *))
            dlsym(ctx->tdl_so, "TDL_Detection");
        ctx->tdl_tracking = (int32_t (*)(TDLHandle, uint64_t, TDLObject *, TDLTracker *))
            dlsym(ctx->tdl_so, "TDL_Tracking");
        ctx->tdl_release_obj_meta = (int32_t (*)(TDLObject *))dlsym(ctx->tdl_so, "TDL_ReleaseObjectMeta");
        ctx->tdl_release_track_meta = (int32_t (*)(TDLTracker *))dlsym(ctx->tdl_so, "TDL_ReleaseTrackMeta");
        ctx->tdl_encode_frame_raw = (int32_t (*)(TDLHandle, TDLImage, int, uint8_t **, uint32_t *))
            dlsym(ctx->tdl_so, "TDL_EncodeFrameRaw");
        ctx->tdl_ready = (ctx->tdl_create_handle && ctx->tdl_destroy_handle &&
                          ctx->tdl_wrap_frame && ctx->tdl_destroy_image &&
                          ctx->tdl_open_model && ctx->tdl_close_model &&
                          ctx->tdl_detection && ctx->tdl_release_obj_meta);
    }
    if (ctx->tdl_ready && ctx->cfg.enable_jpeg_preview) {
        ctx->tdl_enc_handle = ctx->tdl_create_handle(0);
    }
#endif
#else
    ctx->vpss_get_chn_frame = CVI_VPSS_GetChnFrame;
    ctx->vpss_release_chn_frame = CVI_VPSS_ReleaseChnFrame;
    ctx->vpss_ready = true;
    ctx->sys_mmap_cache = CVI_SYS_MmapCache;
    ctx->sys_mmap = CVI_SYS_Mmap;
    ctx->sys_munmap = CVI_SYS_Munmap;
    ctx->sys_ion_invalidate = CVI_SYS_IonInvalidateCache;
    ctx->sys_ready = true;
    ctx->venc_send_frame = CVI_VENC_SendFrame;
    ctx->venc_get_stream = CVI_VENC_GetStream;
    ctx->venc_release_stream = CVI_VENC_ReleaseStream;
    ctx->venc_ready = true;
#if defined(CHICKSIGHT_HAS_CVIRUNTIME) && CHICKSIGHT_HAS_CVIRUNTIME
    ctx->cvi_register_model = CVI_NN_RegisterModel;
    ctx->cvi_get_io_tensors = CVI_NN_GetInputOutputTensors;
    ctx->cvi_forward = CVI_NN_Forward;
    ctx->cvi_cleanup_model = CVI_NN_CleanupModel;
    ctx->cvi_ready = true;
#endif
#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
    ctx->tdl_create_handle = TDL_CreateHandle;
    ctx->tdl_destroy_handle = TDL_DestroyHandle;
    ctx->tdl_wrap_frame = TDL_WrapFrame;
    ctx->tdl_destroy_image = TDL_DestroyImage;
    ctx->tdl_open_model = TDL_OpenModel;
    ctx->tdl_close_model = TDL_CloseModel;
    ctx->tdl_set_threshold = TDL_SetModelThreshold;
    ctx->tdl_detection = TDL_Detection;
    ctx->tdl_tracking = TDL_Tracking;
    ctx->tdl_release_obj_meta = TDL_ReleaseObjectMeta;
    ctx->tdl_release_track_meta = TDL_ReleaseTrackMeta;
    ctx->tdl_encode_frame_raw = TDL_EncodeFrameRaw;
    ctx->tdl_ready = true;
    if (ctx->cfg.enable_jpeg_preview) ctx->tdl_enc_handle = ctx->tdl_create_handle(0);
#endif
#endif

    CS_LOGI("SG2002", "Runtime probe summary: vpss=%d sys=%d cviruntime=%d venc=%d tdl=%d",
            ctx->vpss_ready ? 1 : 0, ctx->sys_ready ? 1 : 0,
            ctx->cvi_ready ? 1 : 0, ctx->venc_ready ? 1 : 0, ctx->tdl_ready ? 1 : 0);
    return ctx;
}

void cs_sg2002_destroy(cs_sg2002_ctx_t *ctx) {
    if (!ctx) return;
    if (ctx->cam) {
        cs_sg2002_cam_stop(ctx->cam);
        ctx->cam = NULL;
    }
    cs_sg2002_close_model(ctx);
#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
    if (ctx->tdl_enc_handle && ctx->tdl_destroy_handle) {
        ctx->tdl_destroy_handle(ctx->tdl_enc_handle);
        ctx->tdl_enc_handle = NULL;
    }
#endif
#if defined(CHICKSIGHT_TDL_DLOPEN) && CHICKSIGHT_TDL_DLOPEN
    if (ctx->tdl_so) dlclose(ctx->tdl_so);
    if (ctx->cvi_so) dlclose(ctx->cvi_so);
    if (ctx->venc_so) dlclose(ctx->venc_so);
    if (ctx->vpss_so) dlclose(ctx->vpss_so);
    if (ctx->sys_so) dlclose(ctx->sys_so);
    if (ctx->cvikernel_so) dlclose(ctx->cvikernel_so);
    for (int i = ctx->preload_count - 1; i >= 0; i--) {
        if (ctx->preload_sos[i]) dlclose(ctx->preload_sos[i]);
    }
#endif
    free(ctx);
}

bool cs_sg2002_ensure_camera(cs_sg2002_ctx_t *ctx) {
    if (!ctx) return false;
    if (ctx->cam) return true;
    ctx->cam_tried = true;
    ctx->cam = cs_sg2002_cam_start(&ctx->cfg, ctx->preload_sos, ctx->preload_count);
    return ctx->cam != NULL;
}

void cs_sg2002_get_caps(const cs_sg2002_ctx_t *ctx,
                        bool *vpss_ready, bool *cvi_ready, bool *tdl_ready) {
    if (vpss_ready) *vpss_ready = ctx ? ctx->vpss_ready : false;
    if (cvi_ready) *cvi_ready = ctx ? ctx->cvi_ready : false;
    if (tdl_ready) *tdl_ready = ctx ? ctx->tdl_ready : false;
}

#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
static TDLModel resolve_tdl_model(const char *model_type, const char *model_path) {
    if (model_type && model_type[0]) {
        if (strcmp(model_type, "yolov8") == 0 || strcmp(model_type, "yolov11") == 0) return TDL_MODEL_YOLOV8;
        if (strcmp(model_type, "yolov8_coco80") == 0 || strcmp(model_type, "yolov11_coco80") == 0) return TDL_MODEL_YOLOV8_DET_COCO80;
        if (strcmp(model_type, "yolov5") == 0) return TDL_MODEL_YOLOV5;
        if (strcmp(model_type, "yolov5_coco80") == 0) return TDL_MODEL_YOLOV5_DET_COCO80;
        if (strcmp(model_type, "yolov6") == 0) return TDL_MODEL_YOLOV6;
        if (strcmp(model_type, "yolov7") == 0) return TDL_MODEL_YOLOV7;
        if (strcmp(model_type, "yolov10") == 0) return TDL_MODEL_YOLOV10;
        if (strcmp(model_type, "yolox") == 0) return TDL_MODEL_YOLOX;
        if (strcmp(model_type, "ppyoloe") == 0) return TDL_MODEL_PPYOLOE;
    }
    if (model_path) {
        if (strstr(model_path, "coco80") && (strstr(model_path, "yolov8") || strstr(model_path, "yolo11")))
            return TDL_MODEL_YOLOV8_DET_COCO80;
        if (strstr(model_path, "coco80") && strstr(model_path, "yolov5")) return TDL_MODEL_YOLOV5_DET_COCO80;
        if (strstr(model_path, "yolov5")) return TDL_MODEL_YOLOV5;
        if (strstr(model_path, "yolov10")) return TDL_MODEL_YOLOV10;
        if (strstr(model_path, "yolox")) return TDL_MODEL_YOLOX;
    }
    return TDL_MODEL_YOLOV8;
}
#endif

static bool is_yolo_cvi_type(const char *mt) {
    if (!mt || !mt[0]) return true;
    return strcmp(mt, "yolov8") == 0 || strcmp(mt, "yolov8_coco80") == 0 ||
           strcmp(mt, "yolov11") == 0 || strcmp(mt, "yolov11_coco80") == 0 ||
           strcmp(mt, "yolo11") == 0 || strcmp(mt, "custom") == 0;
}

bool cs_sg2002_open_model(cs_sg2002_ctx_t *ctx) {
    if (!ctx || !ctx->cfg.model_path[0]) {
        CS_LOGW("TPU", "No --model path configured; TPU inference inactive");
        return false;
    }
    if (access(ctx->cfg.model_path, R_OK) != 0) {
        CS_LOGE("TPU", "Model file not readable at %s (%s)", ctx->cfg.model_path, strerror(errno));
        return false;
    }

#if defined(CHICKSIGHT_HAS_CVIRUNTIME) && CHICKSIGHT_HAS_CVIRUNTIME
    bool prefer_tdl = (getenv("CHICKSIGHT_PREFER_TDL") != NULL && ctx->tdl_ready);
    if (ctx->cvi_ready && !prefer_tdl && is_yolo_cvi_type(ctx->cfg.model_type)) {
        CVI_RC rc = ctx->cvi_register_model(ctx->cfg.model_path, &ctx->cvi_model);
        if (rc == CVI_RC_SUCCESS && ctx->cvi_model != NULL) {
            CVI_RC io_rc = ctx->cvi_get_io_tensors(ctx->cvi_model, &ctx->cvi_inputs, &ctx->cvi_in_num,
                                                   &ctx->cvi_outputs, &ctx->cvi_out_num);
            if (io_rc == CVI_RC_SUCCESS && ctx->cvi_in_num > 0 && ctx->cvi_out_num > 0) {
                ctx->cvi_model_loaded = true;
                CVI_SHAPE in_sh = get_cvi_shape(ctx, &ctx->cvi_inputs[0]);
                CS_LOGI("TPU", "Loaded .cvimodel via libcviruntime.so (%s): in=%d out=%d",
                        ctx->cfg.model_path, ctx->cvi_in_num, ctx->cvi_out_num);
                CS_LOGI("TPU", "  in[0]: dims=[%d,%d,%d,%d] fmt=%d qscale=%.6f zp=%d mem=%zu",
                        in_sh.dim[0], in_sh.dim[1], in_sh.dim[2], in_sh.dim[3],
                        (int)ctx->cvi_inputs[0].fmt,
                        (double)get_cvi_qscale(ctx, &ctx->cvi_inputs[0]),
                        (int)get_cvi_zero_point(&ctx->cvi_inputs[0]),
                        (size_t)ctx->cvi_inputs[0].mem_size);
                for (int i = 0; i < ctx->cvi_out_num && i < 16; i++) {
                    CVI_SHAPE osh = get_cvi_shape(ctx, &ctx->cvi_outputs[i]);
                    CS_LOGI("TPU", "  out[%d]: ndim=%d dims=[%d,%d,%d,%d] fmt=%d qscale=%.6f zp=%d",
                            i, (int)osh.dim_size,
                            osh.dim[0], osh.dim[1], osh.dim[2], osh.dim[3],
                            (int)ctx->cvi_outputs[i].fmt,
                            (double)get_cvi_qscale(ctx, &ctx->cvi_outputs[i]),
                            (int)get_cvi_zero_point(&ctx->cvi_outputs[i]));
                }
                return true;
            }
            CS_LOGE("TPU", "CVI_NN_GetInputOutputTensors failed rc=%d (in=%d out=%d)",
                    (int)io_rc, ctx->cvi_in_num, ctx->cvi_out_num);
            ctx->cvi_cleanup_model(ctx->cvi_model);
            ctx->cvi_model = NULL;
        } else {
            CS_LOGE("TPU", "CVI_NN_RegisterModel failed rc=%d for %s", (int)rc, ctx->cfg.model_path);
        }
    }
#endif

#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
    if (ctx->tdl_ready) {
        ctx->tdl_handle = ctx->tdl_create_handle(0);
        ctx->tdl_model_id = resolve_tdl_model(ctx->cfg.model_type, ctx->cfg.model_path);
        ctx->tdl_last_thresh = -1.0;
        if (ctx->tdl_handle) {
            const char *mcfg = ctx->cfg.model_config_json[0] ? ctx->cfg.model_config_json : NULL;
            int trc = ctx->tdl_open_model(ctx->tdl_handle, ctx->tdl_model_id,
                                          ctx->cfg.model_path, mcfg, ctx->cfg.vpss_dev);
            if (trc == 0) {
                ctx->tdl_model_loaded = true;
                CS_LOGI("TPU", "Loaded .cvimodel via libtdl_core.so (%s)", ctx->cfg.model_path);
                return true;
            }
            CS_LOGE("TPU", "TDL_OpenModel failed rc=%d for %s", trc, ctx->cfg.model_path);
            ctx->tdl_destroy_handle(ctx->tdl_handle);
            ctx->tdl_handle = NULL;
        }
    }
#endif
    return false;
}

void cs_sg2002_close_model(cs_sg2002_ctx_t *ctx) {
    if (!ctx) return;
#if defined(CHICKSIGHT_HAS_CVIRUNTIME) && CHICKSIGHT_HAS_CVIRUNTIME
    if (ctx->cvi_model_loaded && ctx->cvi_model && ctx->cvi_cleanup_model) {
        ctx->cvi_cleanup_model(ctx->cvi_model);
        ctx->cvi_model = NULL;
        ctx->cvi_model_loaded = false;
    }
#endif
#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
    if (ctx->tdl_handle) {
        if (ctx->tdl_model_loaded && ctx->tdl_close_model) {
            ctx->tdl_close_model(ctx->tdl_handle, ctx->tdl_model_id);
        }
        if (ctx->tdl_destroy_handle) ctx->tdl_destroy_handle(ctx->tdl_handle);
        ctx->tdl_handle = NULL;
        ctx->tdl_model_loaded = false;
    }
#endif
}

bool cs_sg2002_grab_frame(cs_sg2002_ctx_t *ctx, int vpss_grp, int vpss_chn,
                          int timeout_ms, cs_sg2002_frame_t *out_frame,
                          int *out_err_rc) {
    if (out_err_rc) *out_err_rc = -1;
    if (!ctx || !out_frame) return false;
    memset(out_frame, 0, sizeof(*out_frame));

    if (ctx->cam && cs_sg2002_cam_is_direct_vi(ctx->cam)) {
        CVI_S32 ret = cs_sg2002_cam_get_frame(ctx->cam, &out_frame->vframe, (CVI_S32)timeout_ms);
        if (out_err_rc) *out_err_rc = (int)ret;
        if (ret != 0 || out_frame->vframe.stVFrame.u32Width == 0 ||
            out_frame->vframe.stVFrame.u32Height == 0) {
            if (ret == 0) {
                (void)cs_sg2002_cam_release_frame(ctx->cam, &out_frame->vframe);
            }
            return false;
        }
        out_frame->has_vframe = true;
        out_frame->from_vi = true;
        out_frame->width = (int)out_frame->vframe.stVFrame.u32Width;
        out_frame->height = (int)out_frame->vframe.stVFrame.u32Height;
        return true;
    }

    if (!ctx->vpss_ready) return false;

    CVI_S32 ret = ctx->vpss_get_chn_frame((VPSS_GRP)vpss_grp, (VPSS_CHN)vpss_chn,
                                          &out_frame->vframe, (CVI_S32)timeout_ms);
    if (out_err_rc) *out_err_rc = (int)ret;
    if (ret != 0 || out_frame->vframe.stVFrame.u32Width == 0 ||
        out_frame->vframe.stVFrame.u32Height == 0) {
        if (ret == 0) {
            ctx->vpss_release_chn_frame((VPSS_GRP)vpss_grp, (VPSS_CHN)vpss_chn, &out_frame->vframe);
        }
        return false;
    }
    out_frame->has_vframe = true;
    out_frame->from_vi = false;
    out_frame->width = (int)out_frame->vframe.stVFrame.u32Width;
    out_frame->height = (int)out_frame->vframe.stVFrame.u32Height;
    return true;
}

void cs_sg2002_release_frame(cs_sg2002_ctx_t *ctx, int vpss_grp, int vpss_chn,
                             cs_sg2002_frame_t *frame) {
    if (!ctx || !frame) return;
    if (frame->has_vframe) {
        if (frame->from_vi) {
            if (ctx->cam) {
                (void)cs_sg2002_cam_release_frame(ctx->cam, &frame->vframe);
            }
        } else if (ctx->vpss_release_chn_frame) {
            ctx->vpss_release_chn_frame((VPSS_GRP)vpss_grp, (VPSS_CHN)vpss_chn, &frame->vframe);
        }
        frame->has_vframe = false;
        frame->from_vi = false;
    }
}

static bool map_vframe_planes(cs_sg2002_ctx_t *ctx, const VIDEO_FRAME_S *vf,
                              cs_raw_image_t *out_img,
                              void **mapped_ptrs, CVI_U32 *mapped_lens, int *mapped_cnt);

static bool downscale_nv21_for_preview(const cs_raw_image_t *src, int max_w,
                                       cs_raw_image_t *dst, uint8_t **out_buf) {
    if (out_buf) *out_buf = NULL;
    if (!src || !dst || !out_buf || src->width <= max_w) return false;
    if (src->fmt != CS_PIX_NV21 && src->fmt != CS_PIX_NV12) return false;
    if (!src->planes[0] || !src->planes[1]) return false;

    int step = (src->width + max_w - 1) / max_w;
    if (step < 2) step = 2;
    int ow = (src->width / step) & ~1;
    int oh = (src->height / step) & ~1;
    if (ow < 16 || oh < 16) return false;

    size_t y_bytes = (size_t)ow * (size_t)oh;
    size_t uv_bytes = (size_t)ow * (size_t)(oh / 2);
    uint8_t *buf = (uint8_t *)malloc(y_bytes + uv_bytes);
    if (!buf) return false;

    int s0 = src->strides[0] > 0 ? (int)src->strides[0] : src->width;
    int s1 = src->strides[1] > 0 ? (int)src->strides[1] : src->width;
    uint8_t *dy = buf;
    uint8_t *duv = buf + y_bytes;

    for (int y = 0; y < oh; y++) {
        const uint8_t *sy_row = src->planes[0] + (size_t)(y * step) * (size_t)s0;
        uint8_t *dy_row = dy + (size_t)y * (size_t)ow;
        for (int x = 0; x < ow; x++) {
            dy_row[x] = sy_row[x * step];
        }
    }
    int half_oh = oh / 2;
    int half_ow = ow / 2;
    for (int r = 0; r < half_oh; r++) {
        int sr = r * step;
        if (sr >= src->height / 2) sr = src->height / 2 - 1;
        const uint8_t *suv_row = src->planes[1] + (size_t)sr * (size_t)s1;
        uint8_t *duv_row = duv + (size_t)r * (size_t)ow;
        for (int c = 0; c < half_ow; c++) {
            int sc = (c * 2 * step) & ~1;
            if (sc + 1 >= src->width) sc = (src->width - 2) & ~1;
            duv_row[c * 2] = suv_row[sc];
            duv_row[c * 2 + 1] = suv_row[sc + 1];
        }
    }

    memset(dst, 0, sizeof(*dst));
    dst->fmt = src->fmt;
    dst->width = ow;
    dst->height = oh;
    dst->planes[0] = dy;
    dst->planes[1] = duv;
    dst->strides[0] = (uint32_t)ow;
    dst->strides[1] = (uint32_t)ow;
    *out_buf = buf;
    return true;
}

bool cs_sg2002_encode_jpeg_b64(cs_sg2002_ctx_t *ctx, cs_sg2002_frame_t *frame,
                               int vpss_grp, int jpeg_vpss_chn, int vpss_chn,
                               int venc_chn, char **out_b64) {
    if (out_b64) *out_b64 = NULL;
    if (!ctx || !frame || !out_b64) return false;

    VIDEO_FRAME_INFO_S jframe;
    bool grabbed_extra = false;
    const VIDEO_FRAME_INFO_S *src_vf = &frame->vframe;
    if (!frame->from_vi && jpeg_vpss_chn >= 0 && jpeg_vpss_chn != vpss_chn && ctx->vpss_ready) {
        memset(&jframe, 0, sizeof(jframe));
        if (ctx->vpss_get_chn_frame((VPSS_GRP)vpss_grp, (VPSS_CHN)jpeg_vpss_chn, &jframe, 200) != 0) {
            return false;
        }
        src_vf = &jframe;
        grabbed_extra = true;
    }

    bool ok = false;
    if (!frame->from_vi && venc_chn >= 0 && ctx->venc_ready) {
        if (ctx->venc_send_frame((VENC_CHN)venc_chn, src_vf, 100) == 0) {
            VENC_STREAM_S stream;
            memset(&stream, 0, sizeof(stream));
            VENC_PACK_S packs[8];
            memset(packs, 0, sizeof(packs));
            stream.pstPack = packs;
            if (ctx->venc_get_stream((VENC_CHN)venc_chn, &stream, 200) == 0) {
                size_t total = 0;
                for (CVI_U32 i = 0; i < stream.u32PackCount && i < 8; i++) {
                    if (packs[i].u32Len > packs[i].u32Offset) {
                        total += packs[i].u32Len - packs[i].u32Offset;
                    }
                }
                if (total > 0 && total < 2 * 1024 * 1024) {
                    uint8_t *raw = (uint8_t *)malloc(total);
                    if (raw) {
                        size_t off = 0;
                        for (CVI_U32 i = 0; i < stream.u32PackCount && i < 8; i++) {
                            if (packs[i].pu8Addr && packs[i].u32Len > packs[i].u32Offset) {
                                size_t n = packs[i].u32Len - packs[i].u32Offset;
                                memcpy(raw + off, packs[i].pu8Addr + packs[i].u32Offset, n);
                                off += n;
                            }
                        }
                        size_t b64_cap = ((off + 2) / 3) * 4 + 32;
                        *out_b64 = (char *)malloc(b64_cap);
                        if (*out_b64) {
                            cs_base64_encode(raw, off, *out_b64, b64_cap);
                            ok = true;
                        }
                        free(raw);
                    }
                }
                ctx->venc_release_stream((VENC_CHN)venc_chn, &stream);
            }
        }
    }
#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
    if (!ok && !frame->from_vi && venc_chn >= 0 && ctx->tdl_enc_handle && ctx->tdl_encode_frame_raw && ctx->tdl_wrap_frame) {
        TDLImage img = ctx->tdl_wrap_frame((void *)src_vf, false, false);
        if (img) {
            uint8_t *enc_buf = NULL;
            uint32_t enc_sz = 0;
            if (ctx->tdl_encode_frame_raw(ctx->tdl_enc_handle, img, venc_chn, &enc_buf, &enc_sz) == 0 &&
                enc_buf && enc_sz > 0) {
                size_t b64_cap = ((enc_sz + 2) / 3) * 4 + 32;
                *out_b64 = (char *)malloc(b64_cap);
                if (*out_b64) {
                    cs_base64_encode(enc_buf, enc_sz, *out_b64, b64_cap);
                    ok = true;
                }
            }
            free(enc_buf);
            ctx->tdl_destroy_image(img);
        }
    }
#endif

    if (!ok) {
        cs_raw_image_t raw_img;
        void *mapped[3] = {0};
        CVI_U32 mapped_len[3] = {0};
        int mapped_cnt = 0;
        if (map_vframe_planes(ctx, &src_vf->stVFrame, &raw_img, mapped, mapped_len, &mapped_cnt)) {
            cs_raw_image_t scaled_img;
            uint8_t *scaled_buf = NULL;
            const cs_raw_image_t *enc_img = &raw_img;
            if (downscale_nv21_for_preview(&raw_img, 640, &scaled_img, &scaled_buf)) {
                enc_img = &scaled_img;
            }
            uint8_t *sw_jpg = NULL;
            size_t sw_len = 0;
            const char *q_env = getenv("CHICKSIGHT_JPEG_QUALITY");
            int jpg_q = (q_env && q_env[0]) ? atoi(q_env) : 65;
            if (jpg_q < 30 || jpg_q > 95) jpg_q = 65;
            if (cs_jpeg_encode_raw(enc_img, jpg_q, &sw_jpg, &sw_len) && sw_jpg && sw_len > 0) {
                size_t b64_cap = ((sw_len + 2) / 3) * 4 + 32;
                *out_b64 = (char *)malloc(b64_cap);
                if (*out_b64) {
                    cs_base64_encode(sw_jpg, sw_len, *out_b64, b64_cap);
                    ok = true;
                    if (!ctx->sw_jpeg_logged) {
                        ctx->sw_jpeg_logged = true;
                        CS_LOGI("JPEG", "Using Pure-C software JPEG preview encoder (%dx%d -> %zu bytes)",
                                enc_img->width, enc_img->height, sw_len);
                    }
                }
            }
            free(sw_jpg);
            free(scaled_buf);
        }
        for (int m = 0; m < mapped_cnt; m++) {
            if (ctx->sys_munmap) ctx->sys_munmap(mapped[m], mapped_len[m]);
        }
    }

    if (grabbed_extra) {
        ctx->vpss_release_chn_frame((VPSS_GRP)vpss_grp, (VPSS_CHN)jpeg_vpss_chn, &jframe);
    }
    return ok;
}

static bool map_vframe_planes(cs_sg2002_ctx_t *ctx, const VIDEO_FRAME_S *vf,
                              cs_raw_image_t *out_img,
                              void **mapped_ptrs, CVI_U32 *mapped_lens, int *mapped_cnt) {
    if (!ctx || !vf || !out_img || !mapped_ptrs || !mapped_lens || !mapped_cnt) return false;
    *mapped_cnt = 0;
    memset(out_img, 0, sizeof(*out_img));
    if (vf->u32Width == 0 || vf->u32Height == 0 || vf->u32Width > 8192 || vf->u32Height > 8192) {
        return false;
    }
    out_img->width = (int)vf->u32Width;
    out_img->height = (int)vf->u32Height;

    PIXEL_FORMAT_E pf = vf->enPixelFormat;
    int planes = 1;
    if (pf == PIXEL_FORMAT_RGB_888) {
        out_img->fmt = CS_PIX_RGB888; planes = 1;
    } else if (pf == PIXEL_FORMAT_BGR_888) {
        out_img->fmt = CS_PIX_BGR888; planes = 1;
    } else if (pf == PIXEL_FORMAT_RGB_888_PLANAR) {
        out_img->fmt = CS_PIX_RGB888_PLANAR; planes = 3;
    } else if (pf == PIXEL_FORMAT_BGR_888_PLANAR) {
        out_img->fmt = CS_PIX_BGR888_PLANAR; planes = 3;
    } else if (pf == PIXEL_FORMAT_NV21) {
        out_img->fmt = CS_PIX_NV21; planes = 2;
    } else if (pf == PIXEL_FORMAT_NV12) {
        out_img->fmt = CS_PIX_NV12; planes = 2;
    } else if (pf == PIXEL_FORMAT_YUV_PLANAR_420) {
        out_img->fmt = CS_PIX_YUV420P; planes = 3;
    } else {
        ctx->map_err_count++;
        if (ctx->map_err_count == 1 || (ctx->map_err_count % 300) == 0) {
            CS_LOGE("SG2002", "Unsupported VPSS pixel format %d (%ux%u)",
                    (int)pf, vf->u32Width, vf->u32Height);
        }
        return false;
    }

    static bool plane_diag_logged = false;
    const char *unc_env = getenv("CHICKSIGHT_SYS_MMAP_UNCACHED");
    bool force_uncached = (unc_env && strcmp(unc_env, "1") == 0);
    for (int p = 0; p < planes; p++) {
        out_img->strides[p] = vf->u32Stride[p];
        if (vf->pu8VirAddr[p]) {
            out_img->planes[p] = vf->pu8VirAddr[p];
        } else if (vf->u64PhyAddr[p] != 0 && ctx->sys_ready) {
            CVI_U32 len = vf->u32Length[p];
            if (len == 0) {
                CVI_U32 def_st = (planes == 1 && (out_img->fmt == CS_PIX_RGB888 || out_img->fmt == CS_PIX_BGR888))
                    ? (vf->u32Width * 3U) : vf->u32Width;
                CVI_U32 st = vf->u32Stride[p] ? vf->u32Stride[p] : def_st;
                if (planes == 3 && out_img->fmt <= CS_PIX_BGR888_PLANAR) {
                    len = st * vf->u32Height;
                } else {
                    len = st * (p == 0 ? vf->u32Height : ((vf->u32Height + 1U) / 2U));
                }
            }
            if (len == 0) goto fail_unmap;
            void *va = (!force_uncached && ctx->sys_mmap_cache)
                ? ctx->sys_mmap_cache(vf->u64PhyAddr[p], len)
                : ctx->sys_mmap(vf->u64PhyAddr[p], len);
            if (!va) {
                ctx->map_err_count++;
                if (ctx->map_err_count == 1 || (ctx->map_err_count % 300) == 0) {
                    CS_LOGE("SG2002", "SYS_Mmap failed for plane=%d phy=0x%llx len=%u",
                            p, (unsigned long long)vf->u64PhyAddr[p], (unsigned)len);
                }
                goto fail_unmap;
            }
            if (!force_uncached && ctx->sys_ion_invalidate) {
                CVI_S32 inv_rc = ctx->sys_ion_invalidate(vf->u64PhyAddr[p], va, len);
                if (inv_rc != 0 && !plane_diag_logged) {
                    CS_LOGW("SG2002", "CVI_SYS_IonInvalidateCache(p=%d phy=0x%llx len=%u) rc=0x%x",
                            p, (unsigned long long)vf->u64PhyAddr[p], (unsigned)len, (unsigned)inv_rc);
                }
            }
            out_img->planes[p] = (const uint8_t *)va;
            mapped_ptrs[*mapped_cnt] = va;
            mapped_lens[*mapped_cnt] = len;
            (*mapped_cnt)++;
        } else {
            ctx->map_err_count++;
            if (ctx->map_err_count == 1 || (ctx->map_err_count % 300) == 0) {
                CS_LOGE("SG2002", "Frame plane %d has null virAddr and no phyAddr/sys_ready=%d",
                        p, ctx->sys_ready ? 1 : 0);
            }
            goto fail_unmap;
        }
    }
    if (!plane_diag_logged && planes == 2 && out_img->planes[0] && out_img->planes[1]) {
        plane_diag_logged = true;
        int w = out_img->width, h = out_img->height;
        int s0 = out_img->strides[0] > 0 ? (int)out_img->strides[0] : w;
        int s1 = out_img->strides[1] > 0 ? (int)out_img->strides[1] : w;
        const uint8_t *y0 = out_img->planes[0];
        const uint8_t *y_mid = out_img->planes[0] + (size_t)(h / 2) * (size_t)s0;
        const uint8_t *y_bot = out_img->planes[0] + (size_t)(h - 4) * (size_t)s0;
        const uint8_t *uv_top = out_img->planes[1];
        const uint8_t *uv_bot = out_img->planes[1] + (size_t)(h / 2 - 4) * (size_t)s1;
        CS_LOGI("SG2002", "Frame planes (%s): p0=0x%llx(len=%u,st=%u) p1=0x%llx(len=%u,st=%u) Y[top=%u,%u mid=%u,%u bot=%u,%u] UV[top=%u,%u bot=%u,%u]",
                force_uncached ? "uncached" : "cached",
                (unsigned long long)vf->u64PhyAddr[0], (unsigned)vf->u32Length[0], (unsigned)vf->u32Stride[0],
                (unsigned long long)vf->u64PhyAddr[1], (unsigned)vf->u32Length[1], (unsigned)vf->u32Stride[1],
                y0[0], y0[1], y_mid[0], y_mid[1], y_bot[0], y_bot[1],
                uv_top[0], uv_top[1], uv_bot[0], uv_bot[1]);
    }
    return true;

fail_unmap:
    for (int m = 0; m < *mapped_cnt; m++) {
        if (ctx->sys_munmap) ctx->sys_munmap(mapped_ptrs[m], mapped_lens[m]);
    }
    *mapped_cnt = 0;
    return false;
}

bool cs_sg2002_run_inference(cs_sg2002_ctx_t *ctx, cs_sg2002_frame_t *frame,
                             uint64_t frame_id, float conf_thresh,
                             cs_parsed_frame_t *out_parsed) {
    if (!ctx || !frame || !out_parsed || !frame->has_vframe) return false;

#if defined(CHICKSIGHT_HAS_CVIRUNTIME) && CHICKSIGHT_HAS_CVIRUNTIME
    if (ctx->cvi_model_loaded) {
        CVI_TENSOR *in_t = &ctx->cvi_inputs[0];
        CVI_SHAPE in_sh = get_cvi_shape(ctx, in_t);
        bool is_nhwc = (in_sh.dim_size == 4 && in_sh.dim[3] == 3);
        int net_h = is_nhwc ? in_sh.dim[1] : (in_sh.dim_size >= 4 ? in_sh.dim[2] : ctx->meta.input_h);
        int net_w = is_nhwc ? in_sh.dim[2] : (in_sh.dim_size >= 4 ? in_sh.dim[3] : ctx->meta.input_w);
        if (net_w <= 0) net_w = ctx->meta.input_w > 0 ? ctx->meta.input_w : 640;
        if (net_h <= 0) net_h = ctx->meta.input_h > 0 ? ctx->meta.input_h : 640;

        cs_tensor_fmt_t in_fmt = CS_TENSOR_UINT8;
        if (!map_cvi_tensor_fmt(in_t->fmt, &in_fmt)) {
            ctx->infer_err_count++;
            if (ctx->infer_err_count == 1 || (ctx->infer_err_count % 300) == 0) {
                CS_LOGE("TPU", "Unsupported CVI input tensor fmt=%d", (int)in_t->fmt);
            }
            return false;
        }

        if (!ctx->first_frame_logged) {
            ctx->first_frame_logged = true;
            const VIDEO_FRAME_S *vf = &frame->vframe.stVFrame;
            CS_LOGI("TPU", "First %s frame: %ux%u fmt=%d stride=[%u,%u,%u] vir0=%d phy0=0x%llx -> net=%dx%d %s",
                    frame->from_vi ? "VI" : "VPSS",
                    vf->u32Width, vf->u32Height, (int)vf->enPixelFormat,
                    vf->u32Stride[0], vf->u32Stride[1], vf->u32Stride[2],
                    vf->pu8VirAddr[0] ? 1 : 0, (unsigned long long)vf->u64PhyAddr[0],
                    net_w, net_h, is_nhwc ? "NHWC" : "NCHW");
        }

        cs_raw_image_t raw_img;
        void *mapped[3] = {0};
        CVI_U32 mapped_len[3] = {0};
        int mapped_cnt = 0;
        if (!map_vframe_planes(ctx, &frame->vframe.stVFrame, &raw_img, mapped, mapped_len, &mapped_cnt)) {
            return false;
        }

        cs_letterbox_t lb;
        memset(&lb, 0, sizeof(lb));
        void *in_ptr = get_cvi_ptr(ctx, in_t);
        if (!in_ptr) {
            for (int m = 0; m < mapped_cnt; m++) ctx->sys_munmap(mapped[m], mapped_len[m]);
            ctx->infer_err_count++;
            if (ctx->infer_err_count == 1 || (ctx->infer_err_count % 300) == 0) {
                CS_LOGE("TPU", "CVI_NN_TensorPtr returned NULL for input tensor");
            }
            return false;
        }
        size_t in_bytes = in_t->mem_size > 0 ? (size_t)in_t->mem_size
                                             : (size_t)net_w * (size_t)net_h * 3 * 4;
        bool prep_ok = cs_yolo_preprocess_image(
            &raw_img, net_w, net_h, is_nhwc, false, in_fmt,
            get_cvi_qscale(ctx, in_t), get_cvi_zero_point(in_t),
            in_ptr, in_bytes, &lb);
        for (int m = 0; m < mapped_cnt; m++) ctx->sys_munmap(mapped[m], mapped_len[m]);
        if (!prep_ok) {
            ctx->infer_err_count++;
            if (ctx->infer_err_count == 1 || (ctx->infer_err_count % 300) == 0) {
                CS_LOGE("TPU", "Preprocess failed (in_bytes=%zu raw=%dx%d fmt=%d)",
                        in_bytes, raw_img.width, raw_img.height, (int)raw_img.fmt);
            }
            return false;
        }

        CVI_RC fwd_rc = ctx->cvi_forward(ctx->cvi_model, ctx->cvi_inputs, ctx->cvi_in_num,
                                         ctx->cvi_outputs, ctx->cvi_out_num);
        if (fwd_rc != CVI_RC_SUCCESS) {
            ctx->infer_err_count++;
            if (ctx->infer_err_count == 1 || (ctx->infer_err_count % 300) == 0) {
                CS_LOGE("TPU", "CVI_NN_Forward failed rc=%d (frame=%llu)",
                        (int)fwd_rc, (unsigned long long)frame_id);
            }
            return false;
        }

        int n_out = ctx->cvi_out_num < 16 ? ctx->cvi_out_num : 16;
        cs_yolo_tensor_view_t views[16];
        memset(views, 0, sizeof(views));
        for (int i = 0; i < n_out; i++) {
            CVI_TENSOR *ot = &ctx->cvi_outputs[i];
            CVI_SHAPE osh = get_cvi_shape(ctx, ot);
            views[i].data = get_cvi_ptr(ctx, ot);
            if (!map_cvi_tensor_fmt(ot->fmt, &views[i].fmt)) views[i].fmt = CS_TENSOR_FP32;
            views[i].dim_count = (int)osh.dim_size;
            for (int d = 0; d < 4 && d < (int)osh.dim_size; d++) views[i].dims[d] = osh.dim[d];
            views[i].qscale = get_cvi_qscale(ctx, ot);
            views[i].zero_point = get_cvi_zero_point(ot);
        }

        float iou_th = (ctx->meta.default_tiou >= 0.1 && ctx->meta.default_tiou <= 0.95)
            ? (float)ctx->meta.default_tiou : 0.45f;
        out_parsed->boxes_count = cs_yolo_decode_outputs(
            views, n_out, &lb, conf_thresh, iou_th,
            ctx->labels, ctx->labels_count, out_parsed->boxes, CS_MAX_BOXES);
        if (!ctx->first_infer_logged) {
            ctx->first_infer_logged = true;
            CS_LOGI("TPU", "First inference decoded %d boxes (conf>=%.2f iou=%.2f)",
                    out_parsed->boxes_count, (double)conf_thresh, (double)iou_th);
        }
        return true;
    }
#endif

#if defined(CHICKSIGHT_HAS_TDL) && CHICKSIGHT_HAS_TDL
    if (ctx->tdl_model_loaded && ctx->tdl_wrap_frame && ctx->tdl_destroy_image) {
        TDLImage timg = ctx->tdl_wrap_frame(&frame->vframe, false, false);
        if (!timg) return false;
        double th = conf_thresh;
        if (th < 0.05) th = 0.05;
        if (th > 0.95) th = 0.95;
        if (ctx->tdl_set_threshold && fabs(th - ctx->tdl_last_thresh) > 0.01) {
            ctx->tdl_set_threshold(ctx->tdl_handle, ctx->tdl_model_id, (float)th);
            ctx->tdl_last_thresh = th;
        }
        TDLObject obj_meta;
        memset(&obj_meta, 0, sizeof(obj_meta));
        if (ctx->tdl_detection(ctx->tdl_handle, ctx->tdl_model_id, timg, &obj_meta) != 0) {
            ctx->tdl_destroy_image(timg);
            return false;
        }
        ctx->tdl_destroy_image(timg);
        TDLTracker track_meta;
        memset(&track_meta, 0, sizeof(track_meta));
        if (ctx->tdl_tracking) {
            (void)ctx->tdl_tracking(ctx->tdl_handle, frame_id, &obj_meta, &track_meta);
        }
        double fw = (double)(out_parsed->frame_width > 0 ? out_parsed->frame_width : 1);
        double fh = (double)(out_parsed->frame_height > 0 ? out_parsed->frame_height : 1);
        bool frame_is_norm = true;
        for (uint32_t i = 0; i < obj_meta.size; i++) {
            const TDLBox *ob = &obj_meta.info[i].box;
            if (ob->x1 > 1.5f || ob->y1 > 1.5f || ob->x2 > 1.5f || ob->y2 > 1.5f) {
                frame_is_norm = false;
                break;
            }
        }
        int n_tracks = (track_meta.info && track_meta.out_num > 0) ? track_meta.out_num : 0;
        if (n_tracks > CS_MAX_BOXES) n_tracks = CS_MAX_BOXES;
        bool tracks_is_norm = frame_is_norm;
        for (int ti = 0; ti < n_tracks; ti++) {
            const TDLBox *tb = &track_meta.info[ti].bbox;
            if (tb->x1 > 1.5f || tb->y1 > 1.5f || tb->x2 > 1.5f || tb->y2 > 1.5f) {
                tracks_is_norm = false;
                break;
            }
        }
        bool track_claimed[CS_MAX_BOXES] = {0};
        for (uint32_t i = 0; i < obj_meta.size && out_parsed->boxes_count < CS_MAX_BOXES; i++) {
            const TDLObjectInfo *oi = &obj_meta.info[i];
            if (!isfinite(oi->score) || oi->score < conf_thresh) continue;
            if (!isfinite(oi->box.x1) || !isfinite(oi->box.y1) ||
                !isfinite(oi->box.x2) || !isfinite(oi->box.y2)) continue;
            double x1 = frame_is_norm ? oi->box.x1 : (oi->box.x1 / fw);
            double y1 = frame_is_norm ? oi->box.y1 : (oi->box.y1 / fh);
            double x2 = frame_is_norm ? oi->box.x2 : (oi->box.x2 / fw);
            double y2 = frame_is_norm ? oi->box.y2 : (oi->box.y2 / fh);
            cs_detected_box_t *b = &out_parsed->boxes[out_parsed->boxes_count++];
            b->x = x1; b->y = y1;
            b->w = x2 > x1 ? (x2 - x1) : 0.0;
            b->h = y2 > y1 ? (y2 - y1) : 0.0;
            b->conf = oi->score;
            b->class_id = oi->class_id;
            if (oi->name[0]) {
                cs_strlcpy(b->label, oi->name, sizeof(b->label));
            } else if (oi->class_id >= 0 && oi->class_id < ctx->labels_count) {
                cs_strlcpy(b->label, ctx->labels[oi->class_id], sizeof(b->label));
            } else if (oi->class_id > 0) {
                snprintf(b->label, sizeof(b->label), "class_%d", oi->class_id);
            } else {
                cs_strlcpy(b->label, "DOC", sizeof(b->label));
            }

            int best_ti = -1;
            double best_iou = 0.30;
            for (int ti = 0; ti < n_tracks; ti++) {
                if (track_claimed[ti] || track_meta.info[ti].id == 0) continue;
                const TDLBox *tb = &track_meta.info[ti].bbox;
                double tx1 = tracks_is_norm ? tb->x1 : (tb->x1 / fw);
                double ty1 = tracks_is_norm ? tb->y1 : (tb->y1 / fh);
                double tx2 = tracks_is_norm ? tb->x2 : (tb->x2 / fw);
                double ty2 = tracks_is_norm ? tb->y2 : (tb->y2 / fh);
                double ix1 = x1 > tx1 ? x1 : tx1, iy1 = y1 > ty1 ? y1 : ty1;
                double ix2 = x2 < tx2 ? x2 : tx2, iy2 = y2 < ty2 ? y2 : ty2;
                double iw = ix2 - ix1, ih = iy2 - iy1;
                if (iw > 0.0 && ih > 0.0) {
                    double inter = iw * ih;
                    double uni = b->w * b->h + (tx2 - tx1) * (ty2 - ty1) - inter;
                    double iou = uni > 1e-9 ? inter / uni : 0.0;
                    if (iou > best_iou) { best_iou = iou; best_ti = ti; }
                }
            }
            if (best_ti >= 0) {
                track_claimed[best_ti] = true;
                b->has_track_id = true;
                snprintf(b->track_id, sizeof(b->track_id), "%llu",
                         (unsigned long long)track_meta.info[best_ti].id);
            } else if (oi->track_id > 0) {
                b->has_track_id = true;
                snprintf(b->track_id, sizeof(b->track_id), "%llu", (unsigned long long)oi->track_id);
            }
        }
        if (ctx->tdl_release_track_meta) ctx->tdl_release_track_meta(&track_meta);
        ctx->tdl_release_obj_meta(&obj_meta);
        return true;
    }
#endif
    (void)frame_id;
    return false;
}

#endif /* CHICKSIGHT_SG2002_TDL */
