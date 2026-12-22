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
#include <time.h>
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
    bool direct_vi;
    int vi_depth;
    int mipi_mac_clk_mhz;
    int mipi_hs_settle;
    SNS_COMBO_DEV_ATTR_S rx_attr;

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
    CVI_S32 (*fn_sys_get_vpss_mode_ex)(VPSS_MODE_S *);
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
    CVI_S32 (*fn_vi_get_chn_frame)(VI_PIPE, VI_CHN, VIDEO_FRAME_INFO_S *, CVI_S32);
    CVI_S32 (*fn_vi_release_chn_frame)(VI_PIPE, VI_CHN, const VIDEO_FRAME_INFO_S *);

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

static bool vpss_proc_has_active_group(const char *path, char *out_row, size_t out_sz) {
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    char buf[512];
    bool in_grp_attr = false;
    bool found = false;
    while (fgets(buf, sizeof(buf), fp)) {
        if (strstr(buf, "VPSS GRP ATTR")) {
            in_grp_attr = true;
            continue;
        }
        if (!in_grp_attr) continue;
        if (strncmp(buf, "---", 3) == 0) break;
        const char *p = buf;
        while (*p == ' ' || *p == '\t' || *p == '#') p++;
        if (p[0] < '0' || p[0] > '9') continue;
        int grp_id = -1, max_w = 0, max_h = 0;
        if (sscanf(p, "%d %d %d", &grp_id, &max_w, &max_h) == 3 &&
            grp_id >= 0 && max_w > 0 && max_h > 0) {
            if (out_row && out_sz > 0) {
                size_t len = strlen(buf);
                while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';
                cs_strlcpy(out_row, buf, out_sz);
            }
            found = true;
            break;
        }
    }
    fclose(fp);
    return found;
}

static bool read_vpss_mode_from_proc(const char *path, char *out_line, size_t out_sz, int *out_isp_dev) {
    if (out_line && out_sz > 0) out_line[0] = '\0';
    if (out_isp_dev) *out_isp_dev = -1;
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    char buf[256];
    bool in_vpss_mode = false;
    bool skipped_header = false;
    bool found = false;
    while (fgets(buf, sizeof(buf), fp)) {
        if (strstr(buf, "VPSS MODE")) {
            in_vpss_mode = true;
            continue;
        }
        if (!in_vpss_mode) continue;
        if (strncmp(buf, "---", 3) == 0) break;
        const char *p = buf;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '\n' || *p == '\r') continue;
        if (!skipped_header && strstr(p, "vpss_mode")) {
            skipped_header = true;
            continue;
        }
        char mode_s[32] = {0}, dev0_s[32] = {0}, dev1_s[32] = {0};
        if (sscanf(p, "%31s %31s %31s", mode_s, dev0_s, dev1_s) == 3) {
            if (out_line && out_sz > 0) {
                snprintf(out_line, out_sz, "mode=%s dev0=%s dev1=%s", mode_s, dev0_s, dev1_s);
            }
            if (out_isp_dev) {
                if (strstr(dev0_s, "isp")) *out_isp_dev = 0;
                else if (strstr(dev1_s, "isp")) *out_isp_dev = 1;
                else *out_isp_dev = -1;
            }
            found = true;
            break;
        }
    }
    fclose(fp);
    return found;
}

static void cam_sleep_ms(int ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

typedef struct {
    bool valid;
    unsigned long ecc;
    unsigned long crc;
    unsigned long hdr;
    unsigned long wc;
    unsigned long fifo_full;
    char decode[24];
    char digital[96];
} mipi_rx_stat_t;

static bool read_mipi_rx_stats(const char *path, int devno, mipi_rx_stat_t *st) {
    if (!st) return false;
    memset(st, 0, sizeof(*st));
    cs_strlcpy(st->decode, "n/a", sizeof(st->decode));
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    char buf[256];
    bool in_info = false;
    bool next_is_digital = false;
    while (fgets(buf, sizeof(buf), fp)) {
        if (strstr(buf, "MIPI info")) {
            in_info = true;
            continue;
        }
        if (!in_info) continue;
        if (next_is_digital) {
            size_t len = strlen(buf);
            while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';
            const char *p = buf;
            while (*p == ' ' || *p == '\t') p++;
            cs_strlcpy(st->digital, p, sizeof(st->digital));
            next_is_digital = false;
            continue;
        }
        if (strstr(buf, "Digital:")) {
            next_is_digital = true;
            continue;
        }
        if (!st->valid) {
            int d = -1;
            unsigned long ecc = 0, crc = 0, hdr = 0, wc = 0, ff = 0;
            char dec[24] = {0};
            if (sscanf(buf, " %d %lu %lu %lu %lu %lu %23s",
                       &d, &ecc, &crc, &hdr, &wc, &ff, dec) == 7 && d == devno) {
                st->valid = true;
                st->ecc = ecc;
                st->crc = crc;
                st->hdr = hdr;
                st->wc = wc;
                st->fifo_full = ff;
                cs_strlcpy(st->decode, dec, sizeof(st->decode));
            }
        }
    }
    fclose(fp);
    return st->valid;
}

static bool read_vi_dbg_counters(const char *path, unsigned long *out_pre_fe,
                                 unsigned long *out_fps, unsigned long *out_sof) {
    if (out_pre_fe) *out_pre_fe = 0;
    if (out_fps) *out_fps = 0;
    if (out_sof) *out_sof = 0;
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    char buf[256];
    bool found = false;
    while (fgets(buf, sizeof(buf), fp)) {
        unsigned long v = 0;
        if (out_pre_fe && strstr(buf, "VIPreFECh0Cnt") && sscanf(buf, " %*[^:]:%lu", &v) == 1) {
            *out_pre_fe = v;
            found = true;
        } else if (out_fps && strstr(buf, "VIFPS") && !strstr(buf, "VIDevFPS") &&
                   sscanf(buf, " %*[^:]:%lu", &v) == 1) {
            *out_fps = v;
            found = true;
        } else if (out_sof && strstr(buf, "VISofCh0Cnt") && sscanf(buf, " %*[^:]:%lu", &v) == 1) {
            *out_sof = v;
            found = true;
        }
    }
    fclose(fp);
    return found;
}

static bool mipi_decode_is_raw(const char *dec) {
    return dec && strncasecmp(dec, "raw", 3) == 0;
}

static int mac_clk_mhz_to_enum(int mhz) {
    if (mhz >= 500) return (int)RX_MAC_CLK_600M;
    if (mhz >= 300) return (int)RX_MAC_CLK_400M;
    return (int)RX_MAC_CLK_200M;
}

static int mac_clk_enum_to_mhz(int e) {
    if (e == (int)RX_MAC_CLK_600M) return 600;
    if (e == (int)RX_MAC_CLK_400M) return 400;
    return 200;
}

static void apply_mipi_candidate(cs_sg2002_cam_t *cam, int mhz, int settle) {
    cam->rx_attr.mac_clk = mac_clk_mhz_to_enum(mhz);
    if (settle > 0) {
        cam->rx_attr.mipi_attr.dphy.enable = 1;
        cam->rx_attr.mipi_attr.dphy.hs_settle = (unsigned char)settle;
    } else {
        cam->rx_attr.mipi_attr.dphy.enable = 0;
        cam->rx_attr.mipi_attr.dphy.hs_settle = 0;
    }
    cam->mipi_mac_clk_mhz = mhz;
    cam->mipi_hs_settle = settle;
    if (cam->fn_mipi_set_mipi_attr) {
        CVI_S32 rc = cam->fn_mipi_set_mipi_attr(cam->mipi_dev, &cam->rx_attr);
        if (rc != CVI_SUCCESS) {
            CS_LOGW("CAM", "MIPI autotune SetMipiAttr(mac=%dM hs=%d) rc=0x%x",
                    mhz, settle, (unsigned)rc);
        }
    }
}

static bool sample_mipi_lock(int devno, int settle_ms, int measure_ms,
                             mipi_rx_stat_t *s1_out, unsigned long *d_ecc_out,
                             unsigned long *d_crc_out, unsigned long *d_wc_out,
                             unsigned long *d_pre_fe_out, unsigned long *fps_out) {
    cam_sleep_ms(settle_ms);
    mipi_rx_stat_t s0, s1;
    unsigned long fe0 = 0, fe1 = 0, fps0 = 0, fps1 = 0, sof0 = 0, sof1 = 0;
    read_mipi_rx_stats("/proc/mipi-rx", devno, &s0);
    read_vi_dbg_counters("/proc/cvitek/vi_dbg", &fe0, &fps0, &sof0);
    cam_sleep_ms(measure_ms);
    read_mipi_rx_stats("/proc/mipi-rx", devno, &s1);
    read_vi_dbg_counters("/proc/cvitek/vi_dbg", &fe1, &fps1, &sof1);

    unsigned long d_ecc = (s1.ecc >= s0.ecc) ? (s1.ecc - s0.ecc) : s1.ecc;
    unsigned long d_crc = (s1.crc >= s0.crc) ? (s1.crc - s0.crc) : s1.crc;
    unsigned long d_wc  = (s1.wc >= s0.wc)   ? (s1.wc - s0.wc)   : s1.wc;
    unsigned long d_fe  = (fe1 >= fe0)       ? (fe1 - fe0)       : 0;
    if (s1_out) *s1_out = s1;
    if (d_ecc_out) *d_ecc_out = d_ecc;
    if (d_crc_out) *d_crc_out = d_crc;
    if (d_wc_out) *d_wc_out = d_wc;
    if (d_pre_fe_out) *d_pre_fe_out = d_fe;
    if (fps_out) *fps_out = fps1;

    return s1.valid && mipi_decode_is_raw(s1.decode) &&
           ((d_ecc <= 5 && d_crc <= 5 && s1.ecc < 65536) || d_fe >= 2 || fps1 >= 2);
}

static void probe_and_autotune_mipi_rx(cs_sg2002_cam_t *cam, bool user_forced_both) {
    if (!cam || !cam->fn_mipi_set_mipi_attr) return;
    int autotune_en = parse_env_int("CHICKSIGHT_MIPI_AUTOTUNE", user_forced_both ? 0 : 1, 0, 1);

    mipi_rx_stat_t s1;
    unsigned long d_ecc = 0, d_crc = 0, d_wc = 0, d_fe = 0, fps = 0;
    bool locked = sample_mipi_lock(cam->mipi_dev, 500, 350, &s1, &d_ecc, &d_crc, &d_wc, &d_fe, &fps);
    CS_LOGI("CAM", "MIPI lock check (init mac=%dM hs=%d): decode=%s ecc=%lu(+%lu) crc=%lu(+%lu) wc=%lu(+%lu) preFE=+%lu fps=%lu dig=[%s]",
            cam->mipi_mac_clk_mhz, cam->mipi_hs_settle,
            s1.decode, s1.ecc, d_ecc, s1.crc, d_crc, s1.wc, d_wc, d_fe, fps, s1.digital);
    if (locked || !autotune_en) return;

    static const struct { int mhz; int settle; } cands[] = {
        { 400, 0  },
        { 200, 14 }, { 200, 18 }, { 200, 22 }, { 200, 26 },
        { 200, 10 }, { 200, 30 }, { 200, 6  },
        { 400, 14 }, { 400, 18 }, { 400, 22 }, { 400, 26 },
        { 600, 0  }, { 600, 14 }, { 600, 22 },
    };

    int best_mhz = cam->mipi_mac_clk_mhz;
    int best_settle = cam->mipi_hs_settle;
    unsigned long best_ecc = d_ecc;
    unsigned long best_fe = d_fe;
    bool best_raw = mipi_decode_is_raw(s1.decode);
    char best_dec[24];
    cs_strlcpy(best_dec, s1.decode, sizeof(best_dec));

    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) {
            if (!cam->sns_obj || !cam->sns_obj->pfnStandby || !cam->sns_obj->pfnRestart) break;
            CS_LOGW("CAM", "MIPI-RX still unlocked; retrying with sensor standby/restart");
            cam->sns_obj->pfnStandby((VI_PIPE)cam->vi_pipe);
            cam_sleep_ms(60);
            apply_mipi_candidate(cam, 200, 0);
            cam_sleep_ms(20);
            cam->sns_obj->pfnRestart((VI_PIPE)cam->vi_pipe);
            locked = sample_mipi_lock(cam->mipi_dev, 350, 300, &s1, &d_ecc, &d_crc, &d_wc, &d_fe, &fps);
            CS_LOGI("CAM", "MIPI lock check (post-restart mac=200M hs=0): decode=%s ecc=%lu(+%lu) crc=%lu(+%lu) preFE=+%lu fps=%lu",
                    s1.decode, s1.ecc, d_ecc, s1.crc, d_crc, d_fe, fps);
            if (locked) return;
        }
        size_t n = (pass == 0) ? (sizeof(cands) / sizeof(cands[0])) : 5U;
        for (size_t i = 0; i < n; i++) {
            int mhz = cands[i].mhz;
            int settle = cands[i].settle;
            apply_mipi_candidate(cam, mhz, settle);
            locked = sample_mipi_lock(cam->mipi_dev, 200, 260, &s1, &d_ecc, &d_crc, &d_wc, &d_fe, &fps);
            bool is_raw = mipi_decode_is_raw(s1.decode);
            if (locked) {
                CS_LOGI("CAM", "MIPI-RX locked via autotune: mac=%dM hs_settle=%d decode=%s ecc=%lu(+%lu) crc=%lu(+%lu) wc=%lu(+%lu) preFE=+%lu fps=%lu",
                        mhz, settle, s1.decode, s1.ecc, d_ecc, s1.crc, d_crc, s1.wc, d_wc, d_fe, fps);
                return;
            }
            if ((is_raw && !best_raw) ||
                (is_raw == best_raw && d_fe > best_fe) ||
                (is_raw == best_raw && d_fe == best_fe && d_ecc < best_ecc)) {
                best_raw = is_raw;
                best_fe = d_fe;
                best_ecc = d_ecc;
                best_mhz = mhz;
                best_settle = settle;
                cs_strlcpy(best_dec, s1.decode, sizeof(best_dec));
            }
        }
    }

    apply_mipi_candidate(cam, best_mhz, best_settle);
    CS_LOGW("CAM", "MIPI-RX autotune did not lock; kept best mac=%dM hs_settle=%d decode=%s d_ecc=%lu d_preFE=%lu",
            best_mhz, best_settle, best_dec, best_ecc, best_fe);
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
    cam->fn_sys_get_vpss_mode_ex = (CVI_S32 (*)(VPSS_MODE_S *))
        cam_sym(cam, cam->sys_so, "CVI_SYS_GetVPSSModeEx");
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
    cam->fn_vi_get_chn_frame = (CVI_S32 (*)(VI_PIPE, VI_CHN, VIDEO_FRAME_INFO_S *, CVI_S32))
        cam_sym(cam, cam->vi_so, "CVI_VI_GetChnFrame");
    cam->fn_vi_release_chn_frame = (CVI_S32 (*)(VI_PIPE, VI_CHN, const VIDEO_FRAME_INFO_S *))
        cam_sym(cam, cam->vi_so, "CVI_VI_ReleaseChnFrame");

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

bool cs_sg2002_cam_is_direct_vi(const cs_sg2002_cam_t *cam) {
    return cam && cam->active && cam->direct_vi &&
           cam->fn_vi_get_chn_frame && cam->fn_vi_release_chn_frame;
}

CVI_S32 cs_sg2002_cam_get_frame(cs_sg2002_cam_t *cam, VIDEO_FRAME_INFO_S *vf, CVI_S32 timeout_ms) {
    if (!cam || !vf || !cam->direct_vi || !cam->fn_vi_get_chn_frame) return -1;
    return cam->fn_vi_get_chn_frame((VI_PIPE)cam->vi_pipe, (VI_CHN)cam->vi_chn, vf, timeout_ms);
}

CVI_S32 cs_sg2002_cam_release_frame(cs_sg2002_cam_t *cam, const VIDEO_FRAME_INFO_S *vf) {
    if (!cam || !vf || !cam->direct_vi || !cam->fn_vi_release_chn_frame) return -1;
    return cam->fn_vi_release_chn_frame((VI_PIPE)cam->vi_pipe, (VI_CHN)cam->vi_chn, vf);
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

    char active_vpss_row[160] = {0};
    if (vpss_proc_has_active_group("/proc/cvitek/vpss", active_vpss_row, sizeof(active_vpss_row))) {
        CS_LOGI("CAM", "External VPSS group already active (%s); skipping self-init", active_vpss_row);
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

    CS_LOGI("CAM", "step: dlopen %s", sns_lib);
    cam->sns_so = cam_probe_so(sns_lib);
    if (!cam->sns_so) cam->sns_so = cam_probe_so("libsns_full.so");
    if (!cam->sns_so) {
        CS_LOGE("CAM", "Failed to dlopen %s / libsns_full.so", sns_lib);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    CS_LOGI("CAM", "step: dlsym %s (sns_so=%p)", sns_sym, cam->sns_so);
    cam->sns_obj = (ISP_SNS_OBJ_S *)dlsym(cam->sns_so, sns_sym);
    if (!cam->sns_obj) {
        CS_LOGE("CAM", "Symbol %s not found in %s", sns_sym, sns_lib);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    CS_LOGI("CAM", "step: sns_obj=%p sys_exit=%p vb_exit=%p patchI2c=%p setBus=%p getRx=%p regCb=%p",
            (void *)cam->sns_obj,
            (void *)cam->fn_sys_exit, (void *)cam->fn_vb_exit,
            (void *)cam->sns_obj->pfnPatchI2cAddr,
            (void *)cam->sns_obj->pfnSetBusInfo,
            (void *)cam->sns_obj->pfnGetRxAttr,
            (void *)cam->sns_obj->pfnRegisterCallback);

    const char *skip_pre_exit = getenv("CHICKSIGHT_CAM_SKIP_PRE_EXIT");
    if (!skip_pre_exit || strcmp(skip_pre_exit, "1") != 0) {
        CS_LOGI("CAM", "step: CVI_SYS_Exit");
        cam->fn_sys_exit();
        CS_LOGI("CAM", "step: CVI_VB_Exit");
        cam->fn_vb_exit();
    } else {
        CS_LOGI("CAM", "step: skipping pre-exit (CHICKSIGHT_CAM_SKIP_PRE_EXIT=1)");
    }

    const char *mode_env = getenv("CHICKSIGHT_VI_VPSS_MODE");
    bool force_offline = (mode_env && strcasecmp(mode_env, "offline") == 0);
    bool force_vi_off_vpss_on = (mode_env && strcasecmp(mode_env, "vi_off_vpss_on") == 0);
    bool force_online = (mode_env && strcasecmp(mode_env, "online") == 0);

    const char *direct_vi_env = getenv("CHICKSIGHT_CAM_DIRECT_VI");
    bool want_direct_vi = true;
    if (direct_vi_env && (strcmp(direct_vi_env, "0") == 0 || strcasecmp(direct_vi_env, "false") == 0)) {
        want_direct_vi = false;
    } else if ((!direct_vi_env || !direct_vi_env[0]) && (force_online || force_vi_off_vpss_on)) {
        want_direct_vi = false;
    }
    if (want_direct_vi && (!cam->fn_vi_get_chn_frame || !cam->fn_vi_release_chn_frame)) {
        CS_LOGW("CAM", "CVI_VI_GetChnFrame/ReleaseChnFrame unavailable; disabling direct-VI mode");
        want_direct_vi = false;
    }
    cam->direct_vi = want_direct_vi;
    cam->vi_depth = cam->direct_vi ? parse_env_int("CHICKSIGHT_VI_DEPTH", 2, 1, 8) : 0;

    VB_CONFIG_S vb_cfg;
    memset(&vb_cfg, 0, sizeof(vb_cfg));
    int fhd_cnt = 0;
    if (cam->direct_vi) {
        CVI_U32 aw = (CVI_U32)((cam->sns_w + 63) & ~63);
        CVI_U32 fhd_sz = aw * (CVI_U32)cam->sns_h * 3U / 2U;
        fhd_cnt = parse_env_int("CHICKSIGHT_VB_FHD_CNT", 6, 2, 10);
        vb_cfg.u32MaxPoolCnt = 2;
        vb_cfg.astCommPool[0].u32BlkSize = fhd_sz;
        vb_cfg.astCommPool[0].u32BlkCnt = (CVI_U32)fhd_cnt;
        vb_cfg.astCommPool[0].enRemapMode = VB_REMAP_MODE_CACHED;
        vb_cfg.astCommPool[1].u32BlkSize = 192U;
        vb_cfg.astCommPool[1].u32BlkCnt = 4;
        vb_cfg.astCommPool[1].enRemapMode = VB_REMAP_MODE_CACHED;
        CS_LOGI("CAM", "Direct-VI VB pool[0]: %u bytes x %d (depth=%d, total ~%.1f MB)",
                (unsigned)fhd_sz, fhd_cnt, cam->vi_depth,
                (double)((size_t)fhd_sz * (size_t)fhd_cnt) / (1024.0 * 1024.0));
    } else {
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

        fhd_cnt = parse_env_int("CHICKSIGHT_VB_FHD_CNT",
                                (force_offline || force_vi_off_vpss_on) ? 3 : 0, 0, 8);
        if (fhd_cnt > 0) {
            CVI_U32 aw = (CVI_U32)((cam->sns_w + 63) & ~63);
            CVI_U32 fhd_sz = aw * (CVI_U32)cam->sns_h * 3U / 2U;
            if (fhd_sz > 640U * 640U * 3U) {
                vb_cfg.astCommPool[3].u32BlkSize = fhd_sz;
                vb_cfg.astCommPool[3].u32BlkCnt = (CVI_U32)fhd_cnt;
                vb_cfg.astCommPool[3].enRemapMode = VB_REMAP_MODE_CACHED;
                vb_cfg.u32MaxPoolCnt = 4;
                CS_LOGI("CAM", "Added FHD VB pool[3]: size=%u cnt=%d", (unsigned)fhd_sz, fhd_cnt);
            }
        }
    }

    CS_LOGI("CAM", "step: CVI_VB_SetConfig");
    CVI_S32 rc = cam->fn_vb_set_cfg(&vb_cfg);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VB_SetConfig failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    CS_LOGI("CAM", "step: CVI_VB_Init");
    rc = cam->fn_vb_init();
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_VB_Init failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->vb_inited = true;

    CS_LOGI("CAM", "step: CVI_SYS_Init");
    rc = cam->fn_sys_init();
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_SYS_Init failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->sys_inited = true;

    VI_VPSS_MODE_S vi_vpss_mode;
    memset(&vi_vpss_mode, 0, sizeof(vi_vpss_mode));
    int vpss_isp_dev = -1;
    char vpss_proc_mode[128] = {0};

    if (cam->direct_vi || force_offline) {
        vi_vpss_mode.aenMode[0] = VI_OFFLINE_VPSS_OFFLINE;
    } else if (force_vi_off_vpss_on) {
        vi_vpss_mode.aenMode[0] = VI_OFFLINE_VPSS_ONLINE;
    } else {
        vi_vpss_mode.aenMode[0] = VI_ONLINE_VPSS_ONLINE;
    }

    CS_LOGI("CAM", "step: CVI_SYS_SetVIVPSSMode(mode=%d direct_vi=%d)",
            (int)vi_vpss_mode.aenMode[0], cam->direct_vi ? 1 : 0);
    rc = cam->fn_sys_set_vi_vpss_mode(&vi_vpss_mode);
    if (rc != CVI_SUCCESS && !force_offline && !force_online) {
        CS_LOGW("CAM", "VI_VPSS mode %d rc=0x%x; trying VI_OFFLINE_VPSS_ONLINE",
                (int)vi_vpss_mode.aenMode[0], (unsigned)rc);
        vi_vpss_mode.aenMode[0] = VI_OFFLINE_VPSS_ONLINE;
        rc = cam->fn_sys_set_vi_vpss_mode(&vi_vpss_mode);
    }
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_SYS_SetVIVPSSMode failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }

    bool vpss_online = (vi_vpss_mode.aenMode[0] == VI_ONLINE_VPSS_ONLINE ||
                        vi_vpss_mode.aenMode[0] == VI_OFFLINE_VPSS_ONLINE);

    if (vpss_online && cam->fn_sys_set_vpss_mode_ex) {
        const struct {
            const char *name;
            VPSS_MODE_E mode;
            VPSS_INPUT_E in0;
            VPSS_INPUT_E in1;
            VI_PIPE pipe0;
            VI_PIPE pipe1;
        } tries[] = {
            { "SINGLE(in0=ISP,in1=MEM)", VPSS_MODE_SINGLE, VPSS_INPUT_ISP, VPSS_INPUT_MEM, (VI_PIPE)cam->vi_pipe, 0 },
            { "SINGLE(in0=ISP,in1=ISP)", VPSS_MODE_SINGLE, VPSS_INPUT_ISP, VPSS_INPUT_ISP, (VI_PIPE)cam->vi_pipe, (VI_PIPE)cam->vi_pipe },
            { "SINGLE(in0=MEM,in1=ISP)", VPSS_MODE_SINGLE, VPSS_INPUT_MEM, VPSS_INPUT_ISP, 0, (VI_PIPE)cam->vi_pipe },
            { "DUAL(in0=MEM,in1=ISP)",   VPSS_MODE_DUAL,   VPSS_INPUT_MEM, VPSS_INPUT_ISP, 0, (VI_PIPE)cam->vi_pipe },
        };
        for (size_t i = 0; i < sizeof(tries) / sizeof(tries[0]); i++) {
            VPSS_MODE_S vpss_mode_ex;
            memset(&vpss_mode_ex, 0, sizeof(vpss_mode_ex));
            vpss_mode_ex.enMode = tries[i].mode;
            vpss_mode_ex.aenInput[0] = tries[i].in0;
            vpss_mode_ex.aenInput[1] = tries[i].in1;
            vpss_mode_ex.ViPipe[0] = tries[i].pipe0;
            vpss_mode_ex.ViPipe[1] = tries[i].pipe1;
            rc = cam->fn_sys_set_vpss_mode_ex(&vpss_mode_ex);
            read_vpss_mode_from_proc("/proc/cvitek/vpss", vpss_proc_mode, sizeof(vpss_proc_mode), &vpss_isp_dev);
            if (rc == CVI_SUCCESS && vpss_isp_dev < 0) {
                /* Some SG2002 kernels refresh VPSS input routing when SetVIVPSSMode follows SetVPSSModeEx */
                (void)cam->fn_sys_set_vi_vpss_mode(&vi_vpss_mode);
                read_vpss_mode_from_proc("/proc/cvitek/vpss", vpss_proc_mode, sizeof(vpss_proc_mode), &vpss_isp_dev);
            }
            CS_LOGI("CAM", "SetVPSSModeEx[%s] rc=0x%x proc=[%s] isp_dev=%d",
                    tries[i].name, (unsigned)rc, vpss_proc_mode[0] ? vpss_proc_mode : "n/a", vpss_isp_dev);
            if (cam->fn_sys_get_vpss_mode_ex) {
                VPSS_MODE_S rb;
                memset(&rb, 0, sizeof(rb));
                CVI_S32 rb_rc = cam->fn_sys_get_vpss_mode_ex(&rb);
                if (rb_rc == CVI_SUCCESS) {
                    CS_LOGI("CAM", "GetVPSSModeEx: enMode=%d in=[%d,%d] pipe=[%d,%d]",
                            (int)rb.enMode, (int)rb.aenInput[0], (int)rb.aenInput[1],
                            (int)rb.ViPipe[0], (int)rb.ViPipe[1]);
                }
            }
            if (rc == CVI_SUCCESS && vpss_isp_dev >= 0) break;
        }
        if (vpss_isp_dev < 0 && !force_online && !force_vi_off_vpss_on) {
            CS_LOGW("CAM", "No VPSS online ISP dev active (proc=[%s]); falling back to VI_OFFLINE_VPSS_OFFLINE",
                    vpss_proc_mode[0] ? vpss_proc_mode : "n/a");
            vi_vpss_mode.aenMode[0] = VI_OFFLINE_VPSS_OFFLINE;
            if (cam->fn_sys_set_vi_vpss_mode(&vi_vpss_mode) == CVI_SUCCESS) {
                vpss_online = false;
                VPSS_MODE_S vpss_mem;
                memset(&vpss_mem, 0, sizeof(vpss_mem));
                vpss_mem.enMode = VPSS_MODE_SINGLE;
                vpss_mem.aenInput[0] = VPSS_INPUT_MEM;
                vpss_mem.aenInput[1] = VPSS_INPUT_MEM;
                (void)cam->fn_sys_set_vpss_mode_ex(&vpss_mem);
                read_vpss_mode_from_proc("/proc/cvitek/vpss", vpss_proc_mode, sizeof(vpss_proc_mode), &vpss_isp_dev);
                CS_LOGI("CAM", "Fallback offline mode active proc=[%s]",
                        vpss_proc_mode[0] ? vpss_proc_mode : "n/a");
            }
        }
    } else if (!vpss_online && cam->fn_sys_set_vpss_mode_ex) {
        VPSS_MODE_S vpss_mem;
        memset(&vpss_mem, 0, sizeof(vpss_mem));
        vpss_mem.enMode = VPSS_MODE_SINGLE;
        vpss_mem.aenInput[0] = VPSS_INPUT_MEM;
        vpss_mem.aenInput[1] = VPSS_INPUT_MEM;
        rc = cam->fn_sys_set_vpss_mode_ex(&vpss_mem);
        read_vpss_mode_from_proc("/proc/cvitek/vpss", vpss_proc_mode, sizeof(vpss_proc_mode), &vpss_isp_dev);
        CS_LOGI("CAM", "SetVPSSModeEx(SINGLE,MEM) offline rc=0x%x proc=[%s]",
                (unsigned)rc, vpss_proc_mode[0] ? vpss_proc_mode : "n/a");
    } else if (!vpss_online && cam->fn_sys_set_vpss_mode) {
        rc = cam->fn_sys_set_vpss_mode(VPSS_MODE_SINGLE);
        read_vpss_mode_from_proc("/proc/cvitek/vpss", vpss_proc_mode, sizeof(vpss_proc_mode), &vpss_isp_dev);
        CS_LOGI("CAM", "SetVPSSMode(SINGLE) offline rc=0x%x proc=[%s]",
                (unsigned)rc, vpss_proc_mode[0] ? vpss_proc_mode : "n/a");
    } else if (cam->fn_sys_set_vpss_mode) {
        rc = cam->fn_sys_set_vpss_mode(VPSS_MODE_SINGLE);
        read_vpss_mode_from_proc("/proc/cvitek/vpss", vpss_proc_mode, sizeof(vpss_proc_mode), &vpss_isp_dev);
        CS_LOGI("CAM", "SetVPSSMode(SINGLE) rc=0x%x proc=[%s]",
                (unsigned)rc, vpss_proc_mode[0] ? vpss_proc_mode : "n/a");
    }

    if (cam->sns_obj->pfnPatchI2cAddr) {
        CS_LOGI("CAM", "step: sns pfnPatchI2cAddr(0x%02x)", cam->i2c_addr);
        cam->sns_obj->pfnPatchI2cAddr(cam->i2c_addr);
    }
    if (cam->sns_obj->pfnSetBusInfo) {
        CS_LOGI("CAM", "step: sns pfnSetBusInfo(bus=%d)", cam->i2c_bus);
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

    int env_mac_clk = parse_env_int("CHICKSIGHT_MIPI_MAC_CLK", 0, 100, 800);
    int env_hs_settle = parse_env_int("CHICKSIGHT_MIPI_HS_SETTLE", -1, 0, 127);
    int env_mclk_freq = parse_env_int("CHICKSIGHT_SNS_MCLK_FREQ", 0, 20, 40);
    bool user_forced_mipi = (env_mac_clk > 0 && env_hs_settle >= 0);

    SNS_COMBO_DEV_ATTR_S rx_attr;
    memset(&rx_attr, 0, sizeof(rx_attr));
    bool rx_ok = false;
    if (cam->sns_obj->pfnGetRxAttr) {
        CS_LOGI("CAM", "step: sns pfnGetRxAttr");
        rc = cam->sns_obj->pfnGetRxAttr((VI_PIPE)cam->vi_pipe, &rx_attr);
        if (rc == CVI_SUCCESS) {
            rx_ok = true;
        } else {
            CS_LOGW("CAM", "sns pfnGetRxAttr rc=0x%x (using explicit MIPI RAW10 defaults)", (unsigned)rc);
        }
    }
    if (!rx_ok) {
        rx_attr.input_mode = INPUT_MODE_MIPI;
        rx_attr.mac_clk = RX_MAC_CLK_200M;
        rx_attr.mclk.freq = (cam->sensor_kind == CS_CAM_SNS_GC2053)
            ? CAMPLL_FREQ_27M : CAMPLL_FREQ_24M;
        rx_attr.mipi_attr.raw_data_type = RAW_DATA_10BIT;
        rx_attr.mipi_attr.wdr_mode = CVI_MIPI_WDR_MODE_NONE;
        rx_attr.img_size.width = (unsigned int)cam->sns_w;
        rx_attr.img_size.height = (unsigned int)cam->sns_h;
    } else {
        if (rx_attr.img_size.width == 0 || rx_attr.img_size.height == 0) {
            rx_attr.img_size.width = (unsigned int)cam->sns_w;
            rx_attr.img_size.height = (unsigned int)cam->sns_h;
        }
        if (rx_attr.mipi_attr.raw_data_type == RAW_DATA_8BIT) {
            rx_attr.mipi_attr.raw_data_type = RAW_DATA_10BIT;
        }
    }
    if (env_mac_clk > 0) {
        rx_attr.mac_clk = mac_clk_mhz_to_enum(env_mac_clk);
    }
    if (env_mclk_freq > 0) {
        rx_attr.mclk.freq = (env_mclk_freq >= 26) ? CAMPLL_FREQ_27M : CAMPLL_FREQ_24M;
    }
    if (env_hs_settle > 0) {
        rx_attr.mipi_attr.dphy.enable = 1;
        rx_attr.mipi_attr.dphy.hs_settle = (unsigned char)env_hs_settle;
    } else if (env_hs_settle == 0) {
        rx_attr.mipi_attr.dphy.enable = 0;
        rx_attr.mipi_attr.dphy.hs_settle = 0;
    }
    rx_attr.devno = cam->mipi_dev;
    rx_attr.mclk.cam = mclk_id;
    for (int i = 0; i < 5; i++) {
        rx_attr.mipi_attr.lane_id[i] = (int16_t)lane_id[i];
        rx_attr.mipi_attr.pn_swap[i] = (int8_t)pn_swap[i];
    }
    cam->rx_attr = rx_attr;
    cam->mipi_mac_clk_mhz = mac_clk_enum_to_mhz((int)rx_attr.mac_clk);
    cam->mipi_hs_settle = rx_attr.mipi_attr.dphy.enable ? (int)rx_attr.mipi_attr.dphy.hs_settle : 0;
    CS_LOGI("CAM", "MIPI rx_attr: mode=%d mac_clk=%d(%dM) mclk=(cam=%u,freq=%d) raw=%d dphy=(en=%u,hs=%u) size=%ux%u lanes=[%d,%d,%d,%d,%d]",
            (int)rx_attr.input_mode, (int)rx_attr.mac_clk, cam->mipi_mac_clk_mhz,
            rx_attr.mclk.cam, (int)rx_attr.mclk.freq,
            (int)rx_attr.mipi_attr.raw_data_type,
            (unsigned)rx_attr.mipi_attr.dphy.enable, (unsigned)rx_attr.mipi_attr.dphy.hs_settle,
            rx_attr.img_size.width, rx_attr.img_size.height,
            (int)rx_attr.mipi_attr.lane_id[0], (int)rx_attr.mipi_attr.lane_id[1],
            (int)rx_attr.mipi_attr.lane_id[2], (int)rx_attr.mipi_attr.lane_id[3],
            (int)rx_attr.mipi_attr.lane_id[4]);

    CS_LOGI("CAM", "step: MIPI reset/attr/clk/unreset");
    if (cam->fn_mipi_set_mipi_reset) cam->fn_mipi_set_mipi_reset(cam->mipi_dev, 1);
    if (cam->fn_mipi_set_sns_reset) cam->fn_mipi_set_sns_reset(cam->mipi_dev, 1);
    if (cam->fn_mipi_set_mipi_attr) {
        rc = cam->fn_mipi_set_mipi_attr(cam->mipi_dev, &cam->rx_attr);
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
    cam_sleep_ms(50);
    if (cam->fn_mipi_set_sns_reset) {
        rc = cam->fn_mipi_set_sns_reset(cam->mipi_dev, 0);
        if (rc != CVI_SUCCESS) {
            CS_LOGW("CAM", "CVI_MIPI_SetSensorReset(0) rc=0x%x", (unsigned)rc);
        }
    }
    cam_sleep_ms(50);
    if (cam->fn_mipi_set_mipi_reset) {
        rc = cam->fn_mipi_set_mipi_reset(cam->mipi_dev, 0);
        if (rc != CVI_SUCCESS) {
            if (rc == ENOTTY) {
                CS_LOGI("CAM", "CVI_MIPI_SetMipiReset(0) ENOTTY (handled by kernel SetMipiAttr)");
            } else {
                CS_LOGW("CAM", "CVI_MIPI_SetMipiReset(0) rc=0x%x", (unsigned)rc);
            }
        }
    }

    CS_LOGI("CAM", "step: CVI_VI_SetDevAttr/EnableDev/BindPipe");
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
    vi_dev_attr.enInputDataType = VI_DATA_TYPE_RGB;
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

    CS_LOGI("CAM", "step: CVI_VI_CreatePipe/StartPipe");
    VI_PIPE_ATTR_S pipe_attr;
    memset(&pipe_attr, 0, sizeof(pipe_attr));
    pipe_attr.enPipeBypassMode = VI_PIPE_BYPASS_NONE;
    pipe_attr.bYuvSkip = CVI_FALSE;
    pipe_attr.bIspBypass = CVI_FALSE;
    pipe_attr.u32MaxW = (CVI_U32)cam->sns_w;
    pipe_attr.u32MaxH = (CVI_U32)cam->sns_h;
    int sns_bits = parse_env_int("CHICKSIGHT_SNS_BITWIDTH", 10, 10, 12);
    pipe_attr.enPixFmt = (sns_bits == 10)
        ? PIXEL_FORMAT_RGB_BAYER_10BPP : PIXEL_FORMAT_RGB_BAYER_12BPP;
    pipe_attr.enCompressMode = COMPRESS_MODE_NONE;
    pipe_attr.enBitWidth = (sns_bits == 10) ? DATA_BITWIDTH_10 : DATA_BITWIDTH_12;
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

    CS_LOGI("CAM", "step: sns pfnRegisterCallback");
    if (cam->sns_obj->pfnRegisterCallback) {
        rc = cam->sns_obj->pfnRegisterCallback((VI_PIPE)cam->vi_pipe, &cam->ae_lib, &cam->awb_lib);
        if (rc != CVI_SUCCESS) {
            CS_LOGE("CAM", "sns pfnRegisterCallback failed rc=0x%x", (unsigned)rc);
            cs_sg2002_cam_stop(cam);
            return NULL;
        }
        cam->sns_cb_reg = true;
    }
    CS_LOGI("CAM", "step: CVI_AE_Register");
    rc = cam->fn_ae_reg((VI_PIPE)cam->vi_pipe, &cam->ae_lib);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_AE_Register failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->ae_reg = true;

    CS_LOGI("CAM", "step: CVI_AWB_Register");
    rc = cam->fn_awb_reg((VI_PIPE)cam->vi_pipe, &cam->awb_lib);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_AWB_Register failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->awb_reg = true;

    CS_LOGI("CAM", "step: CVI_ISP_MemInit");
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

    CS_LOGI("CAM", "step: CVI_ISP_SetPubAttr");
    rc = cam->fn_isp_set_pub_attr((VI_PIPE)cam->vi_pipe, &pub_attr);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_ISP_SetPubAttr failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    CS_LOGI("CAM", "step: CVI_ISP_Init");
    rc = cam->fn_isp_init((VI_PIPE)cam->vi_pipe);
    if (rc != CVI_SUCCESS) {
        CS_LOGE("CAM", "CVI_ISP_Init failed rc=0x%x", (unsigned)rc);
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->isp_inited = true;

    const char *skip_bin = getenv("CHICKSIGHT_CAM_SKIP_ISP_BIN");
    if (!skip_bin || strcmp(skip_bin, "1") != 0) {
        CS_LOGI("CAM", "step: load_optional_isp_bin(%s)", isp_bin ? isp_bin : "(none)");
        load_optional_isp_bin(cam, isp_bin);
    }

    if (!cam->direct_vi) {
        /* Arm VPSS before VI_EnableChn and ISP_Run so online SBM receives line 0 cleanly */
        read_vpss_mode_from_proc("/proc/cvitek/vpss", vpss_proc_mode, sizeof(vpss_proc_mode), &vpss_isp_dev);
        CVI_U8 vpss_dev = (vpss_online && vpss_isp_dev >= 0)
            ? (CVI_U8)vpss_isp_dev
            : (CVI_U8)(cfg ? cfg->vpss_dev : 0);
        CS_LOGI("CAM", "step: CVI_VPSS_CreateGrp(grp=%d dev=%u online=%d proc=[%s])",
                cam->vpss_grp, (unsigned)vpss_dev, vpss_online ? 1 : 0,
                vpss_proc_mode[0] ? vpss_proc_mode : "n/a");
        VPSS_GRP_ATTR_S grp_attr;
        memset(&grp_attr, 0, sizeof(grp_attr));
        grp_attr.u32MaxW = (CVI_U32)cam->sns_w;
        grp_attr.u32MaxH = (CVI_U32)cam->sns_h;
        grp_attr.enPixelFormat = PIXEL_FORMAT_NV21;
        grp_attr.stFrameRate.s32SrcFrameRate = -1;
        grp_attr.stFrameRate.s32DstFrameRate = -1;
        grp_attr.u8VpssDev = vpss_dev;

        rc = cam->fn_vpss_create_grp((VPSS_GRP)cam->vpss_grp, &grp_attr);
        if (rc != CVI_SUCCESS && (unsigned)rc == 0xc0068003U) {
            CVI_U8 alt_dev = grp_attr.u8VpssDev == 0 ? 1 : 0;
            CS_LOGW("CAM", "CVI_VPSS_CreateGrp(%d) dev=%u rc=0x%x; retrying dev=%u",
                    cam->vpss_grp, (unsigned)grp_attr.u8VpssDev, (unsigned)rc, (unsigned)alt_dev);
            grp_attr.u8VpssDev = alt_dev;
            rc = cam->fn_vpss_create_grp((VPSS_GRP)cam->vpss_grp, &grp_attr);
        }
        if (rc != CVI_SUCCESS) {
            CS_LOGE("CAM", "CVI_VPSS_CreateGrp(%d) failed rc=0x%x (dev=%u)",
                    cam->vpss_grp, (unsigned)rc, (unsigned)grp_attr.u8VpssDev);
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
    } else {
        CS_LOGI("CAM", "step: skipping VPSS setup (DIRECT-VI mode bypasses stuck VPSS)");
    }

    CS_LOGI("CAM", "step: CVI_VI_SetChnAttr/EnableChn (depth=%d)", cam->vi_depth);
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
    vi_chn_attr.u32Depth = (CVI_U32)cam->vi_depth;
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

    const char *skip_bind = getenv("CHICKSIGHT_CAM_SKIP_BIND");
    if (cam->direct_vi) {
        CS_LOGI("CAM", "step: skipping CVI_SYS_Bind(VI->VPSS) (DIRECT-VI mode)");
    } else if (skip_bind && strcmp(skip_bind, "1") == 0) {
        CS_LOGI("CAM", "step: skipping CVI_SYS_Bind(VI->VPSS) (CHICKSIGHT_CAM_SKIP_BIND=1)");
    } else {
        CS_LOGI("CAM", "step: CVI_SYS_Bind(VI->VPSS)");
        MMF_CHN_S src_chn = { .enModId = CVI_ID_VI, .s32DevId = cam->vi_dev, .s32ChnId = cam->vi_chn };
        MMF_CHN_S dst_chn = { .enModId = CVI_ID_VPSS, .s32DevId = cam->vpss_grp, .s32ChnId = 0 };
        rc = cam->fn_sys_bind(&src_chn, &dst_chn);
        if (rc != CVI_SUCCESS) {
            if (vpss_online) {
                CS_LOGW("CAM", "CVI_SYS_Bind(VI->VPSS) rc=0x%x in online mode (continuing)", (unsigned)rc);
            } else {
                CS_LOGE("CAM", "CVI_SYS_Bind(VI->VPSS) failed rc=0x%x", (unsigned)rc);
                cs_sg2002_cam_stop(cam);
                return NULL;
            }
        } else {
            cam->bound = true;
        }
    }

    CS_LOGI("CAM", "step: pthread ISP_Run");
    if (pthread_create(&cam->isp_thread, NULL, isp_run_thread_fn, cam) != 0) {
        CS_LOGE("CAM", "Failed to start ISP thread");
        cs_sg2002_cam_stop(cam);
        return NULL;
    }
    cam->isp_thread_started = true;
    cam->active = true;
    probe_and_autotune_mipi_rx(cam, user_forced_mipi);
    if (cam->direct_vi) {
        CS_LOGI("CAM", "Self-init camera pipeline active (DIRECT-VI %s %dx%d NV21 depth=%d vb=%d mac=%dM hs=%d)",
                sns_name, cam->sns_w, cam->sns_h, cam->vi_depth, fhd_cnt,
                cam->mipi_mac_clk_mhz, cam->mipi_hs_settle);
    } else {
        CS_LOGI("CAM", "Self-init camera pipeline active (%s %dx%d -> VPSS %d:%d %dx%d %s mac=%dM hs=%d)",
                sns_name, cam->sns_w, cam->sns_h, cam->vpss_grp, cam->vpss_chn,
                cam->out_w, cam->out_h, out_pf == PIXEL_FORMAT_RGB_888 ? "RGB888" : "NV21",
                cam->mipi_mac_clk_mhz, cam->mipi_hs_settle);
    }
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

bool cs_sg2002_cam_is_direct_vi(const cs_sg2002_cam_t *cam) {
    (void)cam;
    return false;
}

CVI_S32 cs_sg2002_cam_get_frame(cs_sg2002_cam_t *cam, VIDEO_FRAME_INFO_S *vf, CVI_S32 timeout_ms) {
    (void)cam;
    (void)vf;
    (void)timeout_ms;
    return -1;
}

CVI_S32 cs_sg2002_cam_release_frame(cs_sg2002_cam_t *cam, const VIDEO_FRAME_INFO_S *vf) {
    (void)cam;
    (void)vf;
    return -1;
}

#endif /* CHICKSIGHT_HAS_VI_ISP */

#endif /* CHICKSIGHT_SG2002_TDL */
