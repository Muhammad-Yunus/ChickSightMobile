#include "cs_sg2002_cvi.h"

#if defined(CHICKSIGHT_SG2002_TDL) && CHICKSIGHT_SG2002_TDL

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <unistd.h>

#if defined(CHICKSIGHT_HAS_VI_ISP) && CHICKSIGHT_HAS_VI_ISP

#include "cvi_ae.h"
#include "cvi_awb.h"
#include "cvi_comm_isp.h"
#include "cvi_comm_vi.h"
#include "cvi_comm_vpss.h"
#include "cvi_isp.h"
#include "cvi_sns_ctrl.h"
#include "cvi_vi.h"

#if defined(CHICKSIGHT_HAS_CVI_BIN) && CHICKSIGHT_HAS_CVI_BIN
#include "cvi_bin.h"
#endif

#ifndef I2C_SLAVE
#define I2C_SLAVE 0x0703
#endif

#ifndef CVI_AE_LIB_NAME
#define CVI_AE_LIB_NAME "cvi_ae_lib"
#endif
#ifndef CVI_AWB_LIB_NAME
#define CVI_AWB_LIB_NAME "cvi_awb_lib"
#endif

#define CS_CAM_SNS_OV5647 1
#define CS_CAM_SNS_GC2053 2

struct cs_sg2002_cam {
    bool active;
    bool vb_inited;
    bool sys_inited;
    bool ae_reg;
    bool awb_reg;
    bool sns_cb_reg;
    bool vi_dev_en;
    bool vi_pipe_created;
    bool vi_pipe_started;
    bool isp_inited;
    bool isp_thread_started;
    bool vi_chn_en;
    bool vpss_grp_created;
    bool vpss_chn_en;
    bool vpss_grp_started;
    bool bound;

    int sensor_kind;
    int i2c_bus;
    int i2c_addr;
    int mipi_dev;
    int vi_dev;
    int vi_pipe;
    int vi_chn;
    int vpss_grp;
    int vpss_chn;
    int sns_w;
    int sns_h;
    int out_w;
    int out_h;
    float sns_fps;

    void *vi_so;
    void *sys_so;
    void *vb_so;
    void *vpss_so;
    void *isp_so;
    void *ae_so;
    void *awb_so;
    void *bin_so;
    void *sns_so;

    ISP_SNS_OBJ_S *sns_obj;
    ALG_LIB_S ae_lib;
    ALG_LIB_S awb_lib;
    pthread_t isp_thread;
    void *const *preloaded;
    int preloaded_count;

    CVI_S32 (*fn_sys_exit)(void);
    CVI_S32 (*fn_sys_init)(void);
    CVI_S32 (*fn_sys_set_vi_vpss_mode)(const VI_VPSS_MODE_S *);
    CVI_S32 (*fn_sys_set_vpss_mode)(VPSS_MODE_E);
    CVI_S32 (*fn_sys_set_vpss_mode_ex)(const VPSS_MODE_S *);
    CVI_S32 (*fn_sys_bind)(const MMF_CHN_S *, const MMF_CHN_S *);
    CVI_S32 (*fn_sys_unbind)(const MMF_CHN_S *, const MMF_CHN_S *);

    CVI_S32 (*fn_vb_exit)(void);
    CVI_S32 (*fn_vb_set_cfg)(const VB_CONFIG_S *);
    CVI_S32 (*fn_vb_init)(void);

    CVI_S32 (*fn_mipi_set_mipi_reset)(CVI_S32, CVI_U32);
    CVI_S32 (*fn_mipi_set_sns_reset)(CVI_S32, CVI_U32);
    CVI_S32 (*fn_mipi_set_sns_clk)(CVI_S32, CVI_U32);
    CVI_S32 (*fn_mipi_set_mipi_attr)(CVI_S32, const CVI_VOID *);

    CVI_S32 (*fn_vi_set_dev_attr)(VI_DEV, const VI_DEV_ATTR_S *);
    CVI_S32 (*fn_vi_enable_dev)(VI_DEV);
    CVI_S32 (*fn_vi_disable_dev)(VI_DEV);
    CVI_S32 (*fn_vi_set_dev_bind_pipe)(VI_DEV, const VI_DEV_BIND_PIPE_S *);
    CVI_S32 (*fn_vi_create_pipe)(VI_PIPE, const VI_PIPE_ATTR_S *);
    CVI_S32 (*fn_vi_destroy_pipe)(VI_PIPE);
    CVI_S32 (*fn_vi_start_pipe)(VI_PIPE);
    CVI_S32 (*fn_vi_stop_pipe)(VI_PIPE);
    CVI_S32 (*fn_vi_set_chn_attr)(VI_PIPE, VI_CHN, const VI_CHN_ATTR_S *);
    CVI_S32 (*fn_vi_enable_chn)(VI_PIPE, VI_CHN);
    CVI_S32 (*fn_vi_disable_chn)(VI_PIPE, VI_CHN);

    CVI_S32 (*fn_ae_reg)(VI_PIPE, ALG_LIB_S *);
    CVI_S32 (*fn_ae_unreg)(VI_PIPE, ALG_LIB_S *);
    CVI_S32 (*fn_awb_reg)(VI_PIPE, ALG_LIB_S *);
    CVI_S32 (*fn_awb_unreg)(VI_PIPE, ALG_LIB_S *);

    CVI_S32 (*fn_isp_mem_init)(VI_PIPE);
    CVI_S32 (*fn_isp_set_pub_attr)(VI_PIPE, const ISP_PUB_ATTR_S *);
    CVI_S32 (*fn_isp_init)(VI_PIPE);
    CVI_S32 (*fn_isp_run)(VI_PIPE);
    CVI_S32 (*fn_isp_exit)(VI_PIPE);

    CVI_S32 (*fn_vpss_create_grp)(VPSS_GRP, const VPSS_GRP_ATTR_S *);
    CVI_S32 (*fn_vpss_destroy_grp)(VPSS_GRP);
    CVI_S32 (*fn_vpss_reset_grp)(VPSS_GRP);
    CVI_S32 (*fn_vpss_set_chn_attr)(VPSS_GRP, VPSS_CHN, const VPSS_CHN_ATTR_S *);
    CVI_S32 (*fn_vpss_enable_chn)(VPSS_GRP, VPSS_CHN);
    CVI_S32 (*fn_vpss_disable_chn)(VPSS_GRP, VPSS_CHN);
    CVI_S32 (*fn_vpss_start_grp)(VPSS_GRP);
    CVI_S32 (*fn_vpss_stop_grp)(VPSS_GRP);
};

static void *cam_probe_so(const char *lib_name) {
    static const char *const dirs[] = {
        "/opt/chicksight/lib",
        "/userdata/chicksight/lib",
        "/mnt/system/usr/lib",
        "/mnt/system/lib",
        "/mnt/system/usr/lib/3rd",
        "/usr/lib",
        "/usr/local/lib"
    };
    char path[256];
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", dirs[i], lib_name);
        (void)dlerror();
        void *h = dlopen(path, RTLD_LAZY | RTLD_GLOBAL);
        if (h) return h;
    }
    (void)dlerror();
    return dlopen(lib_name, RTLD_LAZY | RTLD_GLOBAL);
}

static void *cam_sym(const cs_sg2002_cam_t *cam, void *primary, const char *name) {
    if (primary) {
        void *p = dlsym(primary, name);
        if (p) return p;
    }
    if (cam && cam->preloaded) {
        for (int i = 0; i < cam->preloaded_count; i++) {
            if (cam->preloaded[i]) {
                void *p = dlsym(cam->preloaded[i], name);
                if (p) return p;
            }
        }
    }
    return dlsym(RTLD_DEFAULT, name);
}

static int parse_env_int(const char *name, int def_val, int lo, int hi) {
    const char *s = getenv(name);
    if (!s || !s[0]) return def_val;
    char *end = NULL;
    long v = strtol(s, &end, 0);
    if (end == s || v < lo || v > hi) return def_val;
    return (int)v;
}

static void parse_env_int_array(const char *name, int *out, int count) {
    const char *s = getenv(name);
    if (!s || !s[0]) return;
    int vals[8] = {0};
    int idx = 0;
    const char *p = s;
    while (*p && idx < count && idx < 8) {
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        if (!*p) break;
        char *end = NULL;
        long v = strtol(p, &end, 10);
        if (end == p) return;
        vals[idx++] = (int)v;
        p = end;
    }
    if (idx == count) {
        for (int i = 0; i < count; i++) out[i] = vals[i];
    }
}

static bool i2c_probe_addr(int bus, int addr) {
    char dev[32];
    snprintf(dev, sizeof(dev), "/dev/i2c-%d", bus);
    int fd = open(dev, O_RDWR);
    if (fd < 0) return false;
    bool found = false;
    if (ioctl(fd, I2C_SLAVE, addr) == 0) {
        uint8_t b = 0;
        if (read(fd, &b, 1) == 1) found = true;
    }
    close(fd);
    return found;
}

static bool proc_file_has_active_rows(const char *path, const char *marker_empty) {
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    char buf[512];
    bool has_data = false;
    while (fgets(buf, sizeof(buf), fp)) {
        if (marker_empty && strstr(buf, marker_empty)) {
            has_data = false;
            break;
        }
        const char *p = buf;
        while (*p == ' ' || *p == '\t') p++;
        if (p[0] >= '0' && p[0] <= '9') {
            has_data = true;
            break;
        }
    }
    fclose(fp);
    return has_data;
}

static void *isp_run_thread_fn(void *arg) {
    cs_sg2002_cam_t *cam = (cs_sg2002_cam_t *)arg;
    CS_LOGI("CAM", "ISP thread started (pipe=%d)", cam->vi_pipe);
    CVI_S32 rc = cam->fn_isp_run((VI_PIPE)cam->vi_pipe);
    CS_LOGI("CAM", "ISP thread exited (pipe=%d rc=0x%x)", cam->vi_pipe, (unsigned)rc);
    return NULL;
}

static void load_optional_isp_bin(cs_sg2002_cam_t *cam, const char *bin_path) {
#if defined(CHICKSIGHT_HAS_CVI_BIN) && CHICKSIGHT_HAS_CVI_BIN
    if (!bin_path || !bin_path[0] || access(bin_path, R_OK) != 0) return;
    CVI_S32 (*fn_load_bin)(enum CVI_BIN_SECTION_ID, CVI_U8 *) =
        (CVI_S32 (*)(enum CVI_BIN_SECTION_ID, CVI_U8 *))cam_sym(cam, cam->bin_so, "CVI_BIN_LoadParamFromBin");
    if (!fn_load_bin) return;
    FILE *fp = fopen(bin_path, "rb");
    if (!fp) return;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return; }
    long sz = ftell(fp);
    if (sz <= 0 || sz > 4 * 1024 * 1024) { fclose(fp); return; }
    rewind(fp);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return; }
    size_t rd = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (rd == (size_t)sz) {
        CVI_S32 rc = fn_load_bin(CVI_BIN_ID_ISP0, buf);
        if (rc == 0) {
            CS_LOGI("CAM", "Loaded ISP tuning bin %s (%ld bytes)", bin_path, sz);
        } else {
            CS_LOGW("CAM", "CVI_BIN_LoadParamFromBin(%s) rc=0x%x (continuing)", bin_path, (unsigned)rc);
        }
    }
    free(buf);
#else
    (void)cam;
    (void)bin_path;
#endif
}

static int detect_sensor(int *out_bus, int *out_addr) {
    const char *env_sns = getenv("CHICKSIGHT_SENSOR");
    int forced_bus = parse_env_int("CHICKSIGHT_SNS_I2C_BUS", -1, 0, 7);
    int forced_addr = parse_env_int("CHICKSIGHT_SNS_I2C_ADDR", -1, 1, 127);

    if (env_sns && env_sns[0] && strcmp(env_sns, "auto") != 0) {
        if (strcasecmp(env_sns, "ov5647") == 0) {
            *out_bus = forced_bus >= 0 ? forced_bus : 2;
            *out_addr = forced_addr >= 0 ? forced_addr : 0x36;
            return CS_CAM_SNS_OV5647;
        }
        if (strcasecmp(env_sns, "gc2053") == 0) {
            *out_bus = forced_bus >= 0 ? forced_bus : 2;
            *out_addr = forced_addr >= 0 ? forced_addr : 0x3f;
            return CS_CAM_SNS_GC2053;
        }
    }

    int buses[3] = {2, 1, 3};
    int bus_count = 3;
    if (forced_bus >= 0) {
        buses[0] = forced_bus;
        bus_count = 1;
    }
    for (int i = 0; i < bus_count; i++) {
        int b = buses[i];
        if (i2c_probe_addr(b, 0x36)) {
            *out_bus = b;
            *out_addr = forced_addr >= 0 ? forced_addr : 0x36;
            return CS_CAM_SNS_OV5647;
        }
        if (i2c_probe_addr(b, 0x3f)) {
            *out_bus = b;
            *out_addr = forced_addr >= 0 ? forced_addr : 0x3f;
            return CS_CAM_SNS_GC2053;
        }
        if (i2c_probe_addr(b, 0x37)) {
            *out_bus = b;
            *out_addr = forced_addr >= 0 ? forced_addr : 0x37;
            return CS_CAM_SNS_GC2053;
        }
    }

    *out_bus = forced_bus >= 0 ? forced_bus : 2;
    *out_addr = forced_addr >= 0 ? forced_addr : 0x36;
    return CS_CAM_SNS_OV5647;
}

static bool resolve_cam_syms(cs_sg2002_cam_t *cam) {
    cam->sys_so = cam_probe_so("libsys.so");
    cam->vb_so = cam->sys_so;
    cam->vpss_so = cam_probe_so("libvpss.so");
    cam->vi_so = cam_probe_so("libvi.so");
    cam->isp_so = cam_probe_so("libisp.so");
    cam->ae_so = cam_probe_so("libae.so");
    cam->awb_so = cam_probe_so("libawb.so");
    cam->bin_so = cam_probe_so("libcvi_bin.so");

    cam->fn_sys_exit = (CVI_S32 (*)(void))cam_sym(cam, cam->sys_so, "CVI_SYS_Exit");
    cam->fn_sys_init = (CVI_S32 (*)(void))cam_sym(cam, cam->sys_so, "CVI_SYS_Init");
    cam->fn_sys_set_vi_vpss_mode = (CVI_S32 (*)(const VI_VPSS_MODE_S *))
        cam_sym(cam, cam->sys_so, "CVI_SYS_SetVIVPSSMode");
    cam->fn_sys_set_vpss_mode = (CVI_S32 (*)(VPSS_MODE_E))
        cam_sym(cam, cam->sys_so, "CVI_SYS_SetVPSSMode");
    cam->fn_sys_set_vpss_mode_ex = (CVI_S32 (*)(const VPSS_MODE_S *))
        cam_sym(cam, cam->sys_so, "CVI_SYS_SetVPSSModeEx");
    cam->fn_sys_bind = (CVI_S32 (*)(const MMF_CHN_S *, const MMF_CHN_S *))
        cam_sym(cam, cam->sys_so, "CVI_SYS_Bind");
    cam->fn_sys_unbind = (CVI_S32 (*)(const MMF_CHN_S *, const MMF_CHN_S *))
        cam_sym(cam, cam->sys_so, "CVI_SYS_UnBind");

    cam->fn_vb_exit = (CVI_S32 (*)(void))cam_sym(cam, cam->vb_so, "CVI_VB_Exit");
    cam->fn_vb_set_cfg = (CVI_S32 (*)(const VB_CONFIG_S *))cam_sym(cam, cam->vb_so, "CVI_VB_SetConfig");
    cam->fn_vb_init = (CVI_S32 (*)(void))cam_sym(cam, cam->vb_so, "CVI_VB_Init");

    cam->fn_mipi_set_mipi_reset = (CVI_S32 (*)(CVI_S32, CVI_U32))
        cam_sym(cam, cam->vi_so, "CVI_MIPI_SetMipiReset");
    cam->fn_mipi_set_sns_reset = (CVI_S32 (*)(CVI_S32, CVI_U32))
        cam_sym(cam, cam->vi_so, "CVI_MIPI_SetSensorReset");
    cam->fn_mipi_set_sns_clk = (CVI_S32 (*)(CVI_S32, CVI_U32))
        cam_sym(cam, cam->vi_so, "CVI_MIPI_SetSensorClock");
    cam->fn_mipi_set_mipi_attr = (CVI_S32 (*)(CVI_S32, const CVI_VOID *))
        cam_sym(cam, cam->vi_so, "CVI_MIPI_SetMipiAttr");

    cam->fn_vi_set_dev_attr = (CVI_S32 (*)(VI_DEV, const VI_DEV_ATTR_S *))
        cam_sym(cam, cam->vi_so, "CVI_VI_SetDevAttr");
    cam->fn_vi_enable_dev = (CVI_S32 (*)(VI_DEV))cam_sym(cam, cam->vi_so, "CVI_VI_EnableDev");
    cam->fn_vi_disable_dev = (CVI_S32 (*)(VI_DEV))cam_sym(cam, cam->vi_so, "CVI_VI_DisableDev");
    cam->fn_vi_set_dev_bind_pipe = (CVI_S32 (*)(VI_DEV, const VI_DEV_BIND_PIPE_S *))
        cam_sym(cam, cam->vi_so, "CVI_VI_SetDevBindPipe");
    cam->fn_vi_create_pipe = (CVI_S32 (*)(VI_PIPE, const VI_PIPE_ATTR_S *))
        cam_sym(cam, cam->vi_so, "CVI_VI_CreatePipe");
    cam->fn_vi_destroy_pipe = (CVI_S32 (*)(VI_PIPE))cam_sym(cam, cam->vi_so, "CVI_VI_DestroyPipe");
    cam->fn_vi_start_pipe = (CVI_S32 (*)(VI_PIPE))cam_sym(cam, cam->vi_so, "CVI_VI_StartPipe");
    cam->fn_vi_stop_pipe = (CVI_S32 (*)(VI_PIPE))cam_sym(cam, cam->vi_so, "CVI_VI_StopPipe");
    cam->fn_vi_set_chn_attr = (CVI_S32 (*)(VI_PIPE, VI_CHN, const VI_CHN_ATTR_S *))
        cam_sym(cam, cam->vi_so, "CVI_VI_SetChnAttr");
    cam->fn_vi_enable_chn = (CVI_S32 (*)(VI_PIPE, VI_CHN))cam_sym(cam, cam->vi_so, "CVI_VI_EnableChn");
    cam->fn_vi_disable_chn = (CVI_S32 (*)(VI_PIPE, VI_CHN))cam_sym(cam, cam->vi_so, "CVI_VI_DisableChn");

    cam->fn_ae_reg = (CVI_S32 (*)(VI_PIPE, ALG_LIB_S *))cam_sym(cam, cam->ae_so, "CVI_AE_Register");
    cam->fn_ae_unreg = (CVI_S32 (*)(VI_PIPE, ALG_LIB_S *))cam_sym(cam, cam->ae_so, "CVI_AE_UnRegister");
    cam->fn_awb_reg = (CVI_S32 (*)(VI_PIPE, ALG_LIB_S *))cam_sym(cam, cam->awb_so, "CVI_AWB_Register");
    cam->fn_awb_unreg = (CVI_S32 (*)(VI_PIPE, ALG_LIB_S *))cam_sym(cam, cam->awb_so, "CVI_AWB_UnRegister");

    cam->fn_isp_mem_init = (CVI_S32 (*)(VI_PIPE))cam_sym(cam, cam->isp_so, "CVI_ISP_MemInit");
    cam->fn_isp_set_pub_attr = (CVI_S32 (*)(VI_PIPE, const ISP_PUB_ATTR_S *))
        cam_sym(cam, cam->isp_so, "CVI_ISP_SetPubAttr");
    cam->fn_isp_init = (CVI_S32 (*)(VI_PIPE))cam_sym(cam, cam->isp_so, "CVI_ISP_Init");
    cam->fn_isp_run = (CVI_S32 (*)(VI_PIPE))cam_sym(cam, cam->isp_so, "CVI_ISP_Run");
    cam->fn_isp_exit = (CVI_S32 (*)(VI_PIPE))cam_sym(cam, cam->isp_so, "CVI_ISP_Exit");

    cam->fn_vpss_create_grp = (CVI_S32 (*)(VPSS_GRP, const VPSS_GRP_ATTR_S *))
        cam_sym(cam, cam->vpss_so, "CVI_VPSS_CreateGrp");
    cam->fn_vpss_destroy_grp = (CVI_S32 (*)(VPSS_GRP))cam_sym(cam, cam->vpss_so, "CVI_VPSS_DestroyGrp");
    cam->fn_vpss_reset_grp = (CVI_S32 (*)(VPSS_GRP))cam_sym(cam, cam->vpss_so, "CVI_VPSS_ResetGrp");
    cam->fn_vpss_set_chn_attr = (CVI_S32 (*)(VPSS_GRP, VPSS_CHN, const VPSS_CHN_ATTR_S *))
        cam_sym(cam, cam->vpss_so, "CVI_VPSS_SetChnAttr");
    cam->fn_vpss_enable_chn = (CVI_S32 (*)(VPSS_GRP, VPSS_CHN))
        cam_sym(cam, cam->vpss_so, "CVI_VPSS_EnableChn");
    cam->fn_vpss_disable_chn = (CVI_S32 (*)(VPSS_GRP, VPSS_CHN))
        cam_sym(cam, cam->vpss_so, "CVI_VPSS_DisableChn");
    cam->fn_vpss_start_grp = (CVI_S32 (*)(VPSS_GRP))cam_sym(cam, cam->vpss_so, "CVI_VPSS_StartGrp");
    cam->fn_vpss_stop_grp = (CVI_S32 (*)(VPSS_GRP))cam_sym(cam, cam->vpss_so, "CVI_VPSS_StopGrp");

    bool ok = cam->fn_sys_init && cam->fn_sys_exit && cam->fn_sys_set_vi_vpss_mode &&
              cam->fn_sys_bind && cam->fn_sys_unbind &&
              cam->fn_vb_set_cfg && cam->fn_vb_init && cam->fn_vb_exit &&
              cam->fn_vi_set_dev_attr && cam->fn_vi_enable_dev && cam->fn_vi_disable_dev &&
              cam->fn_vi_set_dev_bind_pipe && cam->fn_vi_create_pipe && cam->fn_vi_destroy_pipe &&
              cam->fn_vi_start_pipe && cam->fn_vi_stop_pipe &&
              cam->fn_vi_set_chn_attr && cam->fn_vi_enable_chn && cam->fn_vi_disable_chn &&
              cam->fn_ae_reg && cam->fn_ae_unreg && cam->fn_awb_reg && cam->fn_awb_unreg &&
              cam->fn_isp_mem_init && cam->fn_isp_set_pub_attr && cam->fn_isp_init &&
              cam->fn_isp_run && cam->fn_isp_exit &&
              cam->fn_vpss_create_grp && cam->fn_vpss_destroy_grp &&
              cam->fn_vpss_set_chn_attr && cam->fn_vpss_enable_chn && cam->fn_vpss_disable_chn &&
              cam->fn_vpss_start_grp && cam->fn_vpss_stop_grp;
    if (!ok) {
        CS_LOGE("CAM", "Missing required MPI symbols (sys=%d vb=%d vi=%d isp=%d ae=%d awb=%d vpss=%d mipi=%d)",
                cam->fn_sys_init ? 1 : 0, cam->fn_vb_init ? 1 : 0, cam->fn_vi_enable_chn ? 1 : 0,
                cam->fn_isp_run ? 1 : 0, cam->fn_ae_reg ? 1 : 0, cam->fn_awb_reg ? 1 : 0,
                cam->fn_vpss_start_grp ? 1 : 0, cam->fn_mipi_set_mipi_attr ? 1 : 0);
    }
    return ok;
}

void cs_sg2002_cam_stop(cs_sg2002_cam_t *cam) {
    if (!cam) return;
    if (cam->bound && cam->fn_sys_unbind) {
        MMF_CHN_S src = { .enModId = CVI_ID_VI, .s32DevId = cam->vi_dev, .s32ChnId = cam->vi_chn };
        MMF_CHN_S dst = { .enModId = CVI_ID_VPSS, .s32DevId = cam->vpss_grp, .s32ChnId = 0 };
        cam->fn_sys_unbind(&src, &dst);
        cam->bound = false;
    }
    if (cam->vpss_chn_en && cam->fn_vpss_disable_chn) {
        cam->fn_vpss_disable_chn((VPSS_GRP)cam->vpss_grp, (VPSS_CHN)cam->vpss_chn);
        cam->vpss_chn_en = false;
    }
    if (cam->vpss_grp_started && cam->fn_vpss_stop_grp) {
        cam->fn_vpss_stop_grp((VPSS_GRP)cam->vpss_grp);
        cam->vpss_grp_started = false;
    }
    if (cam->vpss_grp_created && cam->fn_vpss_destroy_grp) {
        cam->fn_vpss_destroy_grp((VPSS_GRP)cam->vpss_grp);
        cam->vpss_grp_created = false;
    }
    if (cam->vi_chn_en && cam->fn_vi_disable_chn) {
        cam->fn_vi_disable_chn((VI_PIPE)cam->vi_pipe, (VI_CHN)cam->vi_chn);
        cam->vi_chn_en = false;
    }
    if (cam->isp_thread_started && cam->fn_isp_exit) {
        cam->fn_isp_exit((VI_PIPE)cam->vi_pipe);
        pthread_join(cam->isp_thread, NULL);
        cam->isp_thread_started = false;
        cam->isp_inited = false;
    } else if (cam->isp_inited && cam->fn_isp_exit) {
        cam->fn_isp_exit((VI_PIPE)cam->vi_pipe);
        cam->isp_inited = false;
    }
    if (cam->vi_pipe_started && cam->fn_vi_stop_pipe) {
        cam->fn_vi_stop_pipe((VI_PIPE)cam->vi_pipe);
        cam->vi_pipe_started = false;
    }
    if (cam->vi_pipe_created && cam->fn_vi_destroy_pipe) {
        cam->fn_vi_destroy_pipe((VI_PIPE)cam->vi_pipe);
        cam->vi_pipe_created = false;
    }
    if (cam->vi_dev_en && cam->fn_vi_disable_dev) {
        cam->fn_vi_disable_dev((VI_DEV)cam->vi_dev);
        cam->vi_dev_en = false;
    }
    if (cam->sns_cb_reg && cam->sns_obj && cam->sns_obj->pfnUnRegisterCallback) {
        cam->sns_obj->pfnUnRegisterCallback((VI_PIPE)cam->vi_pipe, &cam->ae_lib, &cam->awb_lib);
        cam->sns_cb_reg = false;
    }
    if (cam->awb_reg && cam->fn_awb_unreg) {
        cam->fn_awb_unreg((VI_PIPE)cam->vi_pipe, &cam->awb_lib);
        cam->awb_reg = false;
    }
    if (cam->ae_reg && cam->fn_ae_unreg) {
        cam->fn_ae_unreg((VI_PIPE)cam->vi_pipe, &cam->ae_lib);
        cam->ae_reg = false;
    }
    if (cam->fn_mipi_set_sns_reset) cam->fn_mipi_set_sns_reset(cam->mipi_dev, 1);
    if (cam->fn_mipi_set_sns_clk) cam->fn_mipi_set_sns_clk(cam->mipi_dev, 0);
    if (cam->sys_inited && cam->fn_sys_exit) {
        cam->fn_sys_exit();
        cam->sys_inited = false;
    }
    if (cam->vb_inited && cam->fn_vb_exit) {
        cam->fn_vb_exit();
        cam->vb_inited = false;
    }
    cam->active = false;
    if (cam->sns_so) { dlclose(cam->sns_so); cam->sns_so = NULL; }
    if (cam->bin_so) { dlclose(cam->bin_so); cam->bin_so = NULL; }
    if (cam->awb_so) { dlclose(cam->awb_so); cam->awb_so = NULL; }
    if (cam->ae_so) { dlclose(cam->ae_so); cam->ae_so = NULL; }
    if (cam->isp_so) { dlclose(cam->isp_so); cam->isp_so = NULL; }
    if (cam->vi_so) { dlclose(cam->vi_so); cam->vi_so = NULL; }
    if (cam->vpss_so) { dlclose(cam->vpss_so); cam->vpss_so = NULL; }
    if (cam->sys_so) { dlclose(cam->sys_so); cam->sys_so = NULL; }
    free(cam);
}

static ISP_BAYER_FORMAT_E parse_bayer_env(ISP_BAYER_FORMAT_E def_val) {
    const char *s = getenv("CHICKSIGHT_SNS_BAYER");
    if (!s || !s[0]) return def_val;
    if (strcasecmp(s, "rggb") == 0) return BAYER_RGGB;
    if (strcasecmp(s, "grbg") == 0) return BAYER_GRBG;
    if (strcasecmp(s, "gbrg") == 0) return BAYER_GBRG;
    if (strcasecmp(s, "bggr") == 0) return BAYER_BGGR;
    return def_val;
}

static BAYER_FORMAT_E isp_bayer_to_vi_bayer(ISP_BAYER_FORMAT_E b) {
    switch (b) {
        case BAYER_RGGB: return BAYER_FORMAT_RG;
        case BAYER_GRBG: return BAYER_FORMAT_GR;
        case BAYER_GBRG: return BAYER_FORMAT_GB;
        default:         return BAYER_FORMAT_BG;
    }
}

cs_sg2002_cam_t *cs_sg2002_cam_start(const cs_config_t *cfg,
                                     void *const *preloaded_sos, int preloaded_count) {
    const char *auto_env = getenv("CHICKSIGHT_AUTO_INIT_CAM");
    if (auto_env && (strcmp(auto_env, "0") == 0 || strcasecmp(auto_env, "false") == 0)) {
        return NULL;
    }

    if (proc_file_has_active_rows("/proc/cvitek/vpss", NULL) &&
        proc_file_has_active_rows("/proc/cvitek/vi", NULL)) {
        CS_LOGI("CAM", "External VI/VPSS pipeline already active; skipping self-init");
        return NULL;
    }

    cs_sg2002_cam_t *cam = (cs_sg2002_cam_t *)calloc(1, sizeof(*cam));
    if (!cam) return NULL;
    cam->preloaded = preloaded_sos;
    cam->preloaded_count = preloaded_count;
    cam->vpss_grp = cfg ? cfg->vpss_grp : 0;
    cam->vpss_chn = cfg ? cfg->vpss_chn : 0;
    cam->vi_dev = 0;
    cam->vi_pipe = 0;
    cam->vi_chn = 0;
    cam->mipi_dev = 0;

    if (!resolve_cam_syms(cam)) {
        cs_sg2002_cam_stop(cam);
        return NULL;
    }

    cam->sensor_kind = detect_sensor(&cam->i2c_bus, &cam->i2c_addr);
    const char *sns_name = (cam->sensor_kind == CS_CAM_SNS_GC2053) ? "gc2053" : "ov5647";
    const char *sns_lib = (cam->sensor_kind == CS_CAM_SNS_GC2053) ? "libsns_gc2053.so" : "libsns_ov5647.so";
    const char *sns_sym = (cam->sensor_kind == CS_CAM_SNS_GC2053) ? "stSnsGc2053_Obj" : "stSnsOv5647_Obj";
    const char *def_bin = (cam->sensor_kind == CS_CAM_SNS_GC2053)
        ? "/mnt/cfg/param/gcore_gc2053_sdr.bin"
        : "/mnt/cfg/param/ov_ov5647_sdr.bin";
    const char *env_bin = getenv("CHICKSIGHT_ISP_BIN");
    const char *isp_bin = (env_bin && env_bin[0]) ? env_bin : def_bin;

    cam->sns_w = parse_env_int("CHICKSIGHT_SNS_W", 1920, 320, 2592);
    cam->sns_h = parse_env_int("CHICKSIGHT_SNS_H", 1080, 240, 1944);
    cam->sns_fps = (float)parse_env_int("CHICKSIGHT_SNS_FPS", 30, 5, 60);
    cam->out_w = parse_env_int("CHICKSIGHT_VPSS_OUT_W", 640, 160, 1920);
    cam->out_h = parse_env_int("CHICKSIGHT_VPSS_OUT_H", 480, 120, 1080);

    int lane_id[5] = {2, 0, 3, -1, -1};
    int pn_swap[5] = {0, 0, 0, 0, 0};
    parse_env_int_array("CHICKSIGHT_MIPI_LANES", lane_id, 5);
    parse_env_int_array("CHICKSIGHT_MIPI_PNSWAP", pn_swap, 5);
    int mclk_id = parse_env_int("CHICKSIGHT_SNS_MCLK", 0, 0, 3);

    ISP_BAYER_FORMAT_E bayer_isp = parse_bayer_env(
        cam->sensor_kind == CS_CAM_SNS_GC2053 ? BAYER_RGGB : BAYER_GBRG);
    const char *fmt_env = getenv("CHICKSIGHT_VPSS_FMT");
    PIXEL_FORMAT_E out_pf = (fmt_env && strcasecmp(fmt_env, "rgb888") == 0)
        ? PIXEL_FORMAT_RGB_888 : PIXEL_FORMAT_NV21;

    CS_LOGI("CAM", "Starting self-init camera pipeline: sensor=%s i2c=%d:0x%02x lanes=[%d,%d,%d,%d,%d] mclk=%d sns=%dx%d@%.0f out=%dx%d fmt=%s",
            sns_name, cam->i2c_bus, cam->i2c_addr,
            lane_id[0], lane_id[1], lane_id[2], lane_id[3], lane_id[4],
            mclk_id, cam->sns_w, cam->sns_h, (double)cam->sns_fps,
            cam->out_w, cam->out_h,
            out_pf == PIXEL_FORMAT_RGB_888 ? "RGB888" : "NV21");

    cam->sns_so = cam_probe_so(sns_lib);
    if (!cam->sns_so) cam->sns_so = cam_probe_so("libsns_full.so");
    if (!cam->sns_so) {
        CS_LOGE("CAM", "Failed to dlopen %s / libsns_full.so", sns_lib);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->sns_obj = (ISP_SNS_OBJ_S *)dlsym(cam->sns_so, sns_sym);
    if (!cam->sns_obj) {
        CS_LOGE("CAM", "Symbol %s not found in %s", sns_sym, sns_lib);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }

    cam->fn_sys_exit();
    cam->fn_vb_exit();

    VB_CONFIG_S vb_cfg;
    memset(&vb_cfg, 0, sizeof(vb_cfg));
    vb_cfg.u32MaxPoolCnt = 3;
    vb_cfg.astCommPool[0].u32BlkSize = 640U * 640U * 3U;
    vb_cfg.astCommPool[0].u32BlkCnt = 4;
    vb_cfg.astCommPool[0].enRemapMode = VB_REMAP_MODE_CACHED;
    vb_cfg.astCommPool[1].u32BlkSize = 640U * 640U * 3U / 2U;
    vb_cfg.astCommPool[1].u32BlkCnt = 4;
    vb_cfg.astCommPool[1].enRemapMode = VB_REMAP_MODE_CACHED;
    vb_cfg.astCommPool[2].u32BlkSize = 192U;
    vb_cfg.astCommPool[2].u32BlkCnt = 4;
    vb_cfg.astCommPool[2].enRemapMode = VB_REMAP_MODE_CACHED;

    CVI_S32 rc = cam->fn_vb_set_cfg(&vb_cfg);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VB_SetConfig failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    rc = cam->fn_vb_init();
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VB_Init failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vb_inited = true;

    rc = cam->fn_sys_init();
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_SYS_Init failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->sys_inited = true;

    VI_VPSS_MODE_S vi_vpss_mode;
    memset(&vi_vpss_mode, 0, sizeof(vi_vpss_mode));
    vi_vpss_mode.aenMode[0] = VI_ONLINE_VPSS_ONLINE;
    rc = cam->fn_sys_set_vi_vpss_mode(&vi_vpss_mode);
    if (rc != CVI_SUCCESS) {
        CS_LOGW("CAM", "VI_ONLINE_VPSS_ONLINE rc=0x%x; trying VI_OFFLINE_VPSS_ONLINE", (unsigned)rc);
        vi_vpss_mode.aenMode[0] = VI_OFFLINE_VPSS_ONLINE;
        rc = cam->fn_sys_set_vi_vpss_mode(&vi_vpss_mode);
        if (rc != CVI_SUCCESS) {
            CS_LOGE("CAM", "CVI_SYS_SetVIVPSSMode failed rc=0x%x", (unsigned)rc);
            cs_sg2002_cam_stop(cam);
            return NULL;
        }
    }
    if (cam->fn_sys_set_vpss_mode) {
        rc = cam->fn_sys_set_vpss_mode(VPSS_MODE_SINGLE);
        if (rc != CVI_SUCCESS) {
            CS_LOGW("CAM", "CVI_SYS_SetVPSSMode(SINGLE) rc=0x%x (continuing)", (unsigned)rc);
        }
    }

    if (cam->sns_obj->pfnPatchI2cAddr) {
        cam->sns_obj->pfnPatchI2cAddr(cam->i2c_addr);
    }
    if (cam->sns_obj->pfnSetBusInfo) {
        ISP_SNS_COMMBUS_U bus_info;
        memset(&bus_info, 0, sizeof(bus_info));
        bus_info.s8I2cDev = (CVI_S8)cam->i2c_bus;
        rc = cam->sns_obj->pfnSetBusInfo((VI_PIPE)cam->vi_pipe, bus_info);
        if (rc != CVI_SUCCESS) {
            CS_LOGE("CAM", "sns pfnSetBusInfo failed rc=0x%x", (unsigned)rc);
            cs_sg2002_cam_stop(cam);
            return NULL;
        }
    }

    SNS_COMBO_DEV_ATTR_S rx_attr;
    memset(&rx_attr, 0, sizeof(rx_attr));
    if (cam->sns_obj->pfnGetRxAttr) {
        rc = cam->sns_obj->pfnGetRxAttr((VI_PIPE)cam->vi_pipe, &rx_attr);
        if (rc != CVI_SUCCESS) {
            CS_LOGW("CAM", "sns pfnGetRxAttr rc=0x%x (using defaults)", (unsigned)rc);
        }
    }
    rx_attr.devno = cam->mipi_dev;
    rx_attr.mclk.cam = mclk_id;
    for (int i = 0; i < 5; i++) {
        rx_attr.mipi_attr.lane_id[i] = (int16_t)lane_id[i];
        rx_attr.mipi_attr.pn_swap[i] = (int8_t)pn_swap[i];
    }

    if (cam->fn_mipi_set_mipi_reset) cam->fn_mipi_set_mipi_reset(cam->mipi_dev, 1);
    if (cam->fn_mipi_set_sns_reset) cam->fn_mipi_set_sns_reset(cam->mipi_dev, 1);
    if (cam->fn_mipi_set_mipi_attr) {
        rc = cam->fn_mipi_set_mipi_attr(cam->vi_pipe, &rx_attr);
        if (rc != CVI_SUCCESS) {
            CS_LOGE("CAM", "CVI_MIPI_SetMipiAttr failed rc=0x%x", (unsigned)rc);
            cs_sg2002_cam_stop(cam);
            return NULL;
        }
    }
    if (cam->fn_mipi_set_sns_clk) {
        rc = cam->fn_mipi_set_sns_clk(cam->mipi_dev, 1);
        if (rc != CVI_SUCCESS) {
            CS_LOGW("CAM", "CVI_MIPI_SetSensorClock rc=0x%x", (unsigned)rc);
        }
    }
    usleep(20000);
    if (cam->fn_mipi_set_sns_reset) {
        rc = cam->fn_mipi_set_sns_reset(cam->mipi_dev, 0);
        if (rc != CVI_SUCCESS) {
            CS_LOGW("CAM", "CVI_MIPI_SetSensorReset(0) rc=0x%x", (unsigned)rc);
        }
    }
    usleep(20000);

    VI_DEV_ATTR_S vi_dev_attr;
    memset(&vi_dev_attr, 0, sizeof(vi_dev_attr));
    vi_dev_attr.enIntfMode = VI_MODE_MIPI;
    vi_dev_attr.enWorkMode = VI_WORK_MODE_1Multiplex;
    vi_dev_attr.enScanMode = VI_SCAN_PROGRESSIVE;
    vi_dev_attr.as32AdChnId[0] = -1;
    vi_dev_attr.as32AdChnId[1] = -1;
    vi_dev_attr.as32AdChnId[2] = -1;
    vi_dev_attr.as32AdChnId[3] = -1;
    vi_dev_attr.enDataSeq = VI_DATA_SEQ_YUYV;
    vi_dev_attr.enInputDataType = VI_DATA_TYPE_RAW;
    vi_dev_attr.stSize.u32Width = (CVI_U32)cam->sns_w;
    vi_dev_attr.stSize.u32Height = (CVI_U32)cam->sns_h;
    vi_dev_attr.stWDRAttr.enWDRMode = WDR_MODE_NONE;
    vi_dev_attr.enBayerFormat = isp_bayer_to_vi_bayer(bayer_isp);

    rc = cam->fn_vi_set_dev_attr((VI_DEV)cam->vi_dev, &vi_dev_attr);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VI_SetDevAttr failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    rc = cam->fn_vi_enable_dev((VI_DEV)cam->vi_dev);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VI_EnableDev failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vi_dev_en = true;

    VI_DEV_BIND_PIPE_S bind_pipe;
    memset(&bind_pipe, 0, sizeof(bind_pipe));
    bind_pipe.u32Num = 1;
    bind_pipe.PipeId[0] = (VI_PIPE)cam->vi_pipe;
    rc = cam->fn_vi_set_dev_bind_pipe((VI_DEV)cam->vi_dev, &bind_pipe);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VI_SetDevBindPipe failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }

    VI_PIPE_ATTR_S pipe_attr;
    memset(&pipe_attr, 0, sizeof(pipe_attr));
    pipe_attr.enPipeBypassMode = VI_PIPE_BYPASS_NONE;
    pipe_attr.bYuvSkip = CVI_FALSE;
    pipe_attr.bIspBypass = CVI_FALSE;
    pipe_attr.u32MaxW = (CVI_U32)cam->sns_w;
    pipe_attr.u32MaxH = (CVI_U32)cam->sns_h;
    pipe_attr.enPixFmt = PIXEL_FORMAT_RGB_BAYER_12BPP;
    pipe_attr.enCompressMode = COMPRESS_MODE_NONE;
    pipe_attr.enBitWidth = DATA_BITWIDTH_12;
    pipe_attr.stFrameRate.s32SrcFrameRate = -1;
    pipe_attr.stFrameRate.s32DstFrameRate = -1;

    rc = cam->fn_vi_create_pipe((VI_PIPE)cam->vi_pipe, &pipe_attr);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VI_CreatePipe failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vi_pipe_created = true;

    rc = cam->fn_vi_start_pipe((VI_PIPE)cam->vi_pipe);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VI_StartPipe failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vi_pipe_started = true;

    memset(&cam->ae_lib, 0, sizeof(cam->ae_lib));
    memset(&cam->awb_lib, 0, sizeof(cam->awb_lib));
    cam->ae_lib.s32Id = cam->vi_pipe;
    cam->awb_lib.s32Id = cam->vi_pipe;
    cs_strlcpy(cam->ae_lib.acLibName, CVI_AE_LIB_NAME, sizeof(cam->ae_lib.acLibName));
    cs_strlcpy(cam->awb_lib.acLibName, CVI_AWB_LIB_NAME, sizeof(cam->awb_lib.acLibName));

    if (cam->sns_obj->pfnRegisterCallback) {
        rc = cam->sns_obj->pfnRegisterCallback((VI_PIPE)cam->vi_pipe, &cam->ae_lib, &cam->awb_lib);
        if (rc != CVI_SUCCESS) {
            CS_LOGE("CAM", "sns pfnRegisterCallback failed rc=0x%x", (unsigned)rc);
            cs_sg2002_cam_stop(cam);
            return NULL;
        }
        cam->sns_cb_reg = true;
    }
    rc = cam->fn_ae_reg((VI_PIPE)cam->vi_pipe, &cam->ae_lib);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_AE_Register failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->ae_reg = true;

    rc = cam->fn_awb_reg((VI_PIPE)cam->vi_pipe, &cam->awb_lib);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_AWB_Register failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->awb_reg = true;

    rc = cam->fn_isp_mem_init((VI_PIPE)cam->vi_pipe);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_ISP_MemInit failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }

    ISP_PUB_ATTR_S pub_attr;
    memset(&pub_attr, 0, sizeof(pub_attr));
    pub_attr.stWndRect.s32X = 0;
    pub_attr.stWndRect.s32Y = 0;
    pub_attr.stWndRect.u32Width = (CVI_U32)cam->sns_w;
    pub_attr.stWndRect.u32Height = (CVI_U32)cam->sns_h;
    pub_attr.stSnsSize.u32Width = (CVI_U32)cam->sns_w;
    pub_attr.stSnsSize.u32Height = (CVI_U32)cam->sns_h;
    pub_attr.f32FrameRate = cam->sns_fps;
    pub_attr.enBayer = bayer_isp;
    pub_attr.enWDRMode = WDR_MODE_NONE;
    pub_attr.u8SnsMode = 0;

    rc = cam->fn_isp_set_pub_attr((VI_PIPE)cam->vi_pipe, &pub_attr);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_ISP_SetPubAttr failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    rc = cam->fn_isp_init((VI_PIPE)cam->vi_pipe);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_ISP_Init failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->isp_inited = true;

    load_optional_isp_bin(cam, isp_bin);

    if (pthread_create(&cam->isp_thread, NULL, isp_run_thread_fn, cam) != 0) {
        CS_LOGE("CAM", "Failed to start ISP thread");
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->isp_thread_started = true;

    VI_CHN_ATTR_S vi_chn_attr;
    memset(&vi_chn_attr, 0, sizeof(vi_chn_attr));
    vi_chn_attr.stSize.u32Width = (CVI_U32)cam->sns_w;
    vi_chn_attr.stSize.u32Height = (CVI_U32)cam->sns_h;
    vi_chn_attr.enPixelFormat = PIXEL_FORMAT_NV21;
    vi_chn_attr.enDynamicRange = DYNAMIC_RANGE_SDR8;
    vi_chn_attr.enVideoFormat = VIDEO_FORMAT_LINEAR;
    vi_chn_attr.enCompressMode = COMPRESS_MODE_NONE;
    vi_chn_attr.bMirror = CVI_FALSE;
    vi_chn_attr.bFlip = CVI_FALSE;
    vi_chn_attr.u32Depth = 0;
    vi_chn_attr.stFrameRate.s32SrcFrameRate = -1;
    vi_chn_attr.stFrameRate.s32DstFrameRate = -1;

    rc = cam->fn_vi_set_chn_attr((VI_PIPE)cam->vi_pipe, (VI_CHN)cam->vi_chn, &vi_chn_attr);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VI_SetChnAttr failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    rc = cam->fn_vi_enable_chn((VI_PIPE)cam->vi_pipe, (VI_CHN)cam->vi_chn);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VI_EnableChn failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vi_chn_en = true;

    VPSS_GRP_ATTR_S grp_attr;
    memset(&grp_attr, 0, sizeof(grp_attr));
    grp_attr.u32MaxW = (CVI_U32)cam->sns_w;
    grp_attr.u32MaxH = (CVI_U32)cam->sns_h;
    grp_attr.enPixelFormat = PIXEL_FORMAT_NV21;
    grp_attr.stFrameRate.s32SrcFrameRate = -1;
    grp_attr.stFrameRate.s32DstFrameRate = -1;
    grp_attr.u8VpssDev = 0;

    rc = cam->fn_vpss_create_grp((VPSS_GRP)cam->vpss_grp, &grp_attr);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VPSS_CreateGrp(%d) failed rc=0x%x", cam->vpss_grp, (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vpss_grp_created = true;
    if (cam->fn_vpss_reset_grp) (void)cam->fn_vpss_reset_grp((VPSS_GRP)cam->vpss_grp);

    VPSS_CHN_ATTR_S chn_attr;
    memset(&chn_attr, 0, sizeof(chn_attr));
    chn_attr.u32Width = (CVI_U32)cam->out_w;
    chn_attr.u32Height = (CVI_U32)cam->out_h;
    chn_attr.enVideoFormat = VIDEO_FORMAT_LINEAR;
    chn_attr.enPixelFormat = out_pf;
    chn_attr.stFrameRate.s32SrcFrameRate = -1;
    chn_attr.stFrameRate.s32DstFrameRate = -1;
    chn_attr.u32Depth = 1;
    chn_attr.bMirror = CVI_FALSE;
    chn_attr.bFlip = CVI_FALSE;
    chn_attr.stAspectRatio.enMode = ASPECT_RATIO_NONE;

    rc = cam->fn_vpss_set_chn_attr((VPSS_GRP)cam->vpss_grp, (VPSS_CHN)cam->vpss_chn, &chn_attr);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VPSS_SetChnAttr(%d,%d) failed rc=0x%x",
                cam->vpss_grp, cam->vpss_chn, (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    rc = cam->fn_vpss_enable_chn((VPSS_GRP)cam->vpss_grp, (VPSS_CHN)cam->vpss_chn);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VPSS_EnableChn(%d,%d) failed rc=0x%x",
                cam->vpss_grp, cam->vpss_chn, (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vpss_chn_en = true;

    rc = cam->fn_vpss_start_grp((VPSS_GRP)cam->vpss_grp);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VPSS_StartGrp(%d) failed rc=0x%x", cam->vpss_grp, (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vpss_grp_started = true;

    MMF_CHN_S src_chn = { .enModId = CVI_ID_VI, .s32DevId = cam->vi_dev, .s32ChnId = cam->vi_chn };
    MMF_CHN_S dst_chn = { .enModId = CVI_ID_VPSS, .s32DevId = cam->vpss_grp, .s32ChnId = 0 };
    rc = cam->fn_sys_bind(&src_chn, &dst_chn);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_SYS_Bind(VI->VPSS) failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->bound = true;
    cam->active = true;
    CS_LOGI("CAM", "Self-init camera pipeline active (%s %dx%d -> VPSS %d:%d %dx%d %s)",
            sns_name, cam->sns_w, cam->sns_h, cam->vpss_grp, cam->vpss_chn,
            cam->out_w, cam->out_h, out_pf == PIXEL_FORMAT_RGB_888 ? "RGB888" : "NV21");
    return cam;
}

#else /* !CHICKSIGHT_HAS_VI_ISP */

cs_sg2002_cam_t *cs_sg2002_cam_start(const cs_config_t *cfg,
                                     void *const *preloaded_sos, int preloaded_count) {
    (void)cfg;
    (void)preloaded_sos;
    (void)preloaded_count;
    CS_LOGW("CAM", "Built without VI/ISP headers (CHICKSIGHT_HAS_VI_ISP=0); self-init camera unavailable");
    return NULL;
}

void cs_sg2002_cam_stop(cs_sg2002_cam_t *cam) {
    (void)cam;
}

#endif /* CHICKSIGHT_HAS_VI_ISP */

#endif /* CHICKSIGHT_SG2002_TDL */
