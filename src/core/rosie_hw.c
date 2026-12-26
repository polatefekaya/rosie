/* Pure C17 Portable Hardware Probe & Auto-Tiering implementation (zero GLib / zero GTK). */
#ifdef _WIN32
  #define COBJMACROS
  #define WIN32_LEAN_AND_MEAN
  #include <dxgi1_4.h>
  #include <windows.h>
#else
  #include <dirent.h>
  #include <sys/stat.h>
  #include <unistd.h>
  #ifdef __APPLE__
    #include <sys/sysctl.h>
  #endif
#endif

#include "rosie_hw.h"
#include "rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static const IID kHwIID_IDXGIFactory1 = {
    0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}
};
typedef HRESULT (WINAPI *PFN_HwCreateDXGIFactory1)(REFIID riid, void **ppFactory);
#else
static bool read_u64_file(const char *path, uint64_t *out) {
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    unsigned long long val = 0;
    bool ok = (fscanf(fp, "%llu", &val) == 1);
    fclose(fp);
    if (ok && out) *out = (uint64_t)val;
    return ok;
}

static void read_trimmed_line(const char *path, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    if (fgets(out, (int)cap, fp)) {
        char *tr = rosie_str_trim_inplace(out);
        if (tr != out) memmove(out, tr, strlen(tr) + 1);
    }
    fclose(fp);
}

static const char *pci_vendor_label(const char *vendor_hex) {
    if (!vendor_hex) return "GPU";
    if (strstr(vendor_hex, "1002")) return "AMD Radeon";
    if (strstr(vendor_hex, "10de") || strstr(vendor_hex, "10DE")) return "NVIDIA GeForce";
    if (strstr(vendor_hex, "8086")) return "Intel Arc/Graphics";
    return "Discrete GPU";
}
#endif

int rosie_hw_physical_cores(void) {
#ifdef _WIN32
    DWORD len = 0;
    if (!GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &len) &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER && len > 0) {
        BYTE *buf = (BYTE *)malloc((size_t)len);
        if (buf) {
            int cores = 0;
            if (GetLogicalProcessorInformationEx(RelationProcessorCore,
                                                 (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf,
                                                 &len)) {
                DWORD off = 0;
                while (off + sizeof(DWORD) * 2u <= len) {
                    const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *info =
                        (const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *)(buf + off);
                    if (info->Size == 0) break;
                    if (info->Relationship == RelationProcessorCore) cores++;
                    off += info->Size;
                }
            }
            free(buf);
            if (cores > 0) return cores;
        }
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (si.dwNumberOfProcessors > 0) ? (int)si.dwNumberOfProcessors : 1;
#elif defined(__APPLE__)
    int phys = 0;
    size_t sz = sizeof(phys);
    if (sysctlbyname("hw.physicalcpu", &phys, &sz, NULL, 0) == 0 && phys > 0) return phys;
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    return (ncpu > 0) ? (int)ncpu : 1;
#else
    /* Linux: count unique online (physical_package_id, core_id) pairs from sysfs topology.
     * Works identically on AMD SMT, Intel Hybrid P+E, non-SMT ARM64, multi-socket, and VMs! */
    typedef struct { int pkg; int core; } CorePair;
    CorePair seen[1024];
    size_t n_seen = 0u;

    DIR *cpudir = opendir("/sys/devices/system/cpu");
    if (cpudir) {
        struct dirent *de = NULL;
        while ((de = readdir(cpudir)) != NULL) {
            if (strncmp(de->d_name, "cpu", 3) != 0 || !isdigit((unsigned char)de->d_name[3])) continue;
            bool digits_only = true;
            for (const char *p = de->d_name + 3; *p; p++) {
                if (!isdigit((unsigned char)*p)) { digits_only = false; break; }
            }
            if (!digits_only) continue;

            /* Skip offline CPUs (cpu0 has no `online` file and is always online) */
            char p_on[320];
            snprintf(p_on, sizeof(p_on), "/sys/devices/system/cpu/%s/online", de->d_name);
            uint64_t on_v = 1u;
            if (read_u64_file(p_on, &on_v) && on_v == 0u) continue;

            char p_core[320], p_pkg[320];
            snprintf(p_core, sizeof(p_core), "/sys/devices/system/cpu/%s/topology/core_id", de->d_name);
            snprintf(p_pkg,  sizeof(p_pkg),  "/sys/devices/system/cpu/%s/topology/physical_package_id", de->d_name);

            FILE *fc = fopen(p_core, "r");
            if (!fc) continue;
            int core_id = -1;
            bool ok_c = (fscanf(fc, "%d", &core_id) == 1);
            fclose(fc);
            if (!ok_c || core_id < 0) continue;

            int pkg_id = 0;
            FILE *fp = fopen(p_pkg, "r");
            if (fp) {
                int tmp_pkg = 0;
                if (fscanf(fp, "%d", &tmp_pkg) == 1 && tmp_pkg >= 0) pkg_id = tmp_pkg;
                fclose(fp);
            }

            bool dup = false;
            for (size_t i = 0u; i < n_seen; i++) {
                if (seen[i].pkg == pkg_id && seen[i].core == core_id) { dup = true; break; }
            }
            if (!dup && n_seen < ROSIE_ARRAY_LEN(seen)) {
                seen[n_seen].pkg  = pkg_id;
                seen[n_seen].core = core_id;
                n_seen++;
            }
        }
        closedir(cpudir);
    }
    if (n_seen > 0u) return (int)n_seen;

    /* Fallback when /sys is restricted (e.g., containers): parse /proc/cpuinfo unique pairs */
    FILE *cf = fopen("/proc/cpuinfo", "r");
    if (cf) {
        char line[256];
        int cur_pkg = 0, cur_core = -1;
        while (fgets(line, sizeof(line), cf)) {
            if (line[0] == '\n' || line[0] == '\r') {
                if (cur_core >= 0) {
                    bool dup = false;
                    for (size_t i = 0u; i < n_seen; i++) {
                        if (seen[i].pkg == cur_pkg && seen[i].core == cur_core) { dup = true; break; }
                    }
                    if (!dup && n_seen < ROSIE_ARRAY_LEN(seen)) {
                        seen[n_seen].pkg  = cur_pkg;
                        seen[n_seen].core = cur_core;
                        n_seen++;
                    }
                }
                cur_pkg = 0;
                cur_core = -1;
                continue;
            }
            int v = 0;
            if (sscanf(line, "physical id : %d", &v) == 1) cur_pkg = v;
            else if (sscanf(line, "core id : %d", &v) == 1) cur_core = v;
        }
        if (cur_core >= 0) {
            bool dup = false;
            for (size_t i = 0u; i < n_seen; i++) {
                if (seen[i].pkg == cur_pkg && seen[i].core == cur_core) { dup = true; break; }
            }
            if (!dup && n_seen < ROSIE_ARRAY_LEN(seen)) {
                seen[n_seen].pkg  = cur_pkg;
                seen[n_seen].core = cur_core;
                n_seen++;
            }
        }
        fclose(cf);
    }
    if (n_seen > 0u) return (int)n_seen;

    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    return (ncpu > 0) ? (int)ncpu : 1;
#endif
}

int rosie_hw_choose_onnx_threads(int physical_cores, int max_cap) {
    int cap = (max_cap > 0) ? max_cap : 8;
    if (physical_cores < 1) return 1;
    return (physical_cores > cap) ? cap : physical_cores;
}

void rosie_hw_probe(RosieHwInfo *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    rosie_strlcpy(out->gpu_name, "CPU / Integrated", sizeof(out->gpu_name));

#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    out->cpu_threads = (int)(si.dwNumberOfProcessors > 0 ? si.dwNumberOfProcessors : 4);

    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        out->ram_total_mb = (uint64_t)(ms.ullTotalPhys / (1024ULL * 1024ULL));
    }

    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    if (dxgi) {
        PFN_HwCreateDXGIFactory1 create_fn = NULL;
        FARPROC fp = GetProcAddress(dxgi, "CreateDXGIFactory1");
        if (fp) memcpy(&create_fn, &fp, sizeof(create_fn));
        IDXGIFactory1 *fac = NULL;
        if (create_fn && SUCCEEDED(create_fn(&kHwIID_IDXGIFactory1, (void **)&fac)) && fac) {
            uint64_t best_vram = 0;
            for (UINT i = 0;; i++) {
                IDXGIAdapter1 *adp = NULL;
                if (FAILED(IDXGIFactory1_EnumAdapters1(fac, i, &adp)) || !adp) break;
                DXGI_ADAPTER_DESC1 desc;
                if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adp, &desc))) {
                    if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                        uint64_t mb = (uint64_t)(desc.DedicatedVideoMemory / (1024ULL * 1024ULL));
                        if (mb > best_vram) {
                            best_vram = mb;
                            out->vram_total_mb = mb;
                            out->vram_free_mb  = mb;
                            out->has_discrete_gpu = (mb >= 2048);
                            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1,
                                                out->gpu_name, (int)sizeof(out->gpu_name), NULL, NULL);
                        }
                    }
                }
                IDXGIAdapter1_Release(adp);
            }
            IDXGIFactory1_Release(fac);
        }
        FreeLibrary(dxgi);
    }
#else
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    out->cpu_threads = (ncpu > 0) ? (int)ncpu : 4;

    /* System RAM from /proc/meminfo */
    FILE *mf = fopen("/proc/meminfo", "r");
    if (mf) {
        char line[128];
        while (fgets(line, sizeof(line), mf)) {
            unsigned long long kb = 0;
            if (sscanf(line, "MemTotal: %llu kB", &kb) == 1) {
                out->ram_total_mb = (uint64_t)(kb / 1024ULL);
                break;
            }
        }
        fclose(mf);
    }

    /* Probe DRM cards in /sys/class/drm (works instantly on AMD/Intel; zero subprocesses!). */
    DIR *drm = opendir("/sys/class/drm");
    uint64_t best_vram_mb = 0;
    if (drm) {
        struct dirent *de = NULL;
        while ((de = readdir(drm)) != NULL) {
            if (strncmp(de->d_name, "card", 4) != 0) continue;
            if (strchr(de->d_name, '-') != NULL) continue; /* skip connector entries like card0-DP-1 */

            char p_tot[320], p_used[320], p_vend[320], p_prod[320];
            snprintf(p_tot,  sizeof(p_tot),  "/sys/class/drm/%s/device/mem_info_vram_total", de->d_name);
            snprintf(p_used, sizeof(p_used), "/sys/class/drm/%s/device/mem_info_vram_used",  de->d_name);
            snprintf(p_vend, sizeof(p_vend), "/sys/class/drm/%s/device/vendor",              de->d_name);
            snprintf(p_prod, sizeof(p_prod), "/sys/class/drm/%s/device/product_name",        de->d_name);

            uint64_t tot_b = 0;
            if (read_u64_file(p_tot, &tot_b) && tot_b > 0) {
                uint64_t mb = tot_b / (1024ULL * 1024ULL);
                if (mb > best_vram_mb) {
                    best_vram_mb = mb;
                    out->vram_total_mb = mb;
                    uint64_t used_b = 0;
                    if (read_u64_file(p_used, &used_b) && used_b <= tot_b) {
                        out->vram_free_mb = (tot_b - used_b) / (1024ULL * 1024ULL);
                    } else {
                        out->vram_free_mb = mb;
                    }
                    out->has_discrete_gpu = (mb >= 2048);

                    char prod[96] = {0}, vend[32] = {0};
                    read_trimmed_line(p_prod, prod, sizeof(prod));
                    read_trimmed_line(p_vend, vend, sizeof(vend));
                    if (prod[0]) {
                        rosie_strlcpy(out->gpu_name, prod, sizeof(out->gpu_name));
                    } else {
                        snprintf(out->gpu_name, sizeof(out->gpu_name), "%s (%.0f GB)",
                                 pci_vendor_label(vend), (double)mb / 1024.0);
                    }
                }
            }
        }
        closedir(drm);
    }

    /* Fallback for proprietary NVIDIA driver on Linux: query exact total & free VRAM via nvidia-smi
     * (handles RTX 30/40/50, L4, A100, H100 accurately; skipped completely when DRM sysfs succeeded). */
    if (best_vram_mb == 0) {
        FILE *nvp = popen("nvidia-smi --query-gpu=memory.total,memory.free,name "
                          "--format=csv,noheader,nounits 2>/dev/null", "r");
        if (nvp) {
            char line[256];
            while (fgets(line, sizeof(line), nvp)) {
                unsigned long long tot_mb = 0, free_mb = 0;
                char name_buf[128] = {0};
                if (sscanf(line, " %llu , %llu , %127[^\r\n]", &tot_mb, &free_mb, name_buf) >= 2 &&
                    tot_mb > best_vram_mb) {
                    best_vram_mb = (uint64_t)tot_mb;
                    out->vram_total_mb = (uint64_t)tot_mb;
                    out->vram_free_mb  = (free_mb <= tot_mb) ? (uint64_t)free_mb : (uint64_t)tot_mb;
                    out->has_discrete_gpu = (tot_mb >= 2048ULL);
                    char *tr = rosie_str_trim_inplace(name_buf);
                    if (tr && *tr) rosie_strlcpy(out->gpu_name, tr, sizeof(out->gpu_name));
                }
            }
            pclose(nvp);
        }
    }

    /* Last-resort fallback for proprietary NVIDIA driver when nvidia-smi is unavailable */
    if (best_vram_mb == 0) {
        DIR *nv = opendir("/proc/driver/nvidia/gpus");
        if (nv) {
            struct dirent *de = NULL;
            while ((de = readdir(nv)) != NULL) {
                if (de->d_name[0] == '.') continue;
                char p_info[320];
                snprintf(p_info, sizeof(p_info), "/proc/driver/nvidia/gpus/%s/information", de->d_name);
                FILE *nf = fopen(p_info, "r");
                if (!nf) continue;
                char line[160];
                while (fgets(line, sizeof(line), nf)) {
                    if (strncmp(line, "Model:", 6) == 0) {
                        char *val = rosie_str_trim_inplace(line + 6);
                        if (*val) {
                            rosie_strlcpy(out->gpu_name, val, sizeof(out->gpu_name));
                            out->has_discrete_gpu = true;
                            /* Conservative 8 GB estimate when NVIDIA sysfs lacks mem_info_vram_total */
                            if (out->vram_total_mb == 0) {
                                out->vram_total_mb = 8192;
                                out->vram_free_mb  = 8192;
                            }
                        }
                        break;
                    }
                }
                fclose(nf);
                if (out->has_discrete_gpu) break;
            }
            closedir(nv);
        }
    }
#endif

    out->cpu_physical_cores = rosie_hw_physical_cores();
    if (out->cpu_physical_cores > out->cpu_threads && out->cpu_threads > 0) {
        out->cpu_physical_cores = out->cpu_threads;
    }

    if (out->vram_total_mb >= 10240) {
        out->recommended_tier = ROSIE_TIER_HIGH;
    } else if (out->vram_total_mb >= 6144) {
        out->recommended_tier = ROSIE_TIER_BALANCED;
    } else {
        out->recommended_tier = ROSIE_TIER_LIGHT;
    }
}

RosieTierSpec rosie_hw_tier_spec(RosieHwTier tier) {
    switch (tier) {
        case ROSIE_TIER_HIGH:
            return (RosieTierSpec){
                .tier_name  = "high",
                .model_tag  = "gemma4:e4b",
                .use_gpu    = true,
                .gpu_layers = 99,
                .n_ctx      = 8192,
                .summary    = "High · Gemma 4 E4B (Full GPU)",
            };
        case ROSIE_TIER_BALANCED:
            return (RosieTierSpec){
                .tier_name  = "balanced",
                .model_tag  = "gemma4:e2b",
                .use_gpu    = true,
                .gpu_layers = 99,
                .n_ctx      = 4096,
                .summary    = "Balanced · Gemma 4 E2B (Full GPU)",
            };
        case ROSIE_TIER_LIGHT:
        default:
            return (RosieTierSpec){
                .tier_name  = "light",
                .model_tag  = "gemma4:e2b",
                .use_gpu    = false,
                .gpu_layers = 0,
                .n_ctx      = 2048,
                .summary    = "Light · Gemma 4 E2B (CPU Safe)",
            };
    }
}

const char *rosie_hw_tier_name(RosieHwTier tier) {
    return rosie_hw_tier_spec(tier).tier_name;
}

bool rosie_hw_vram_should_evict_peer(uint64_t free_vram_mb,
                                     uint64_t incoming_mb,
                                     uint64_t reserve_mb) {
    if (incoming_mb == 0u) return false;
    if (free_vram_mb == 0u) return true; /* Unknown VRAM headroom -> safely evict peer slot */
    uint64_t eff_reserve = (reserve_mb >= 256u) ? reserve_mb : 1024u;
    return free_vram_mb < (incoming_mb + eff_reserve);
}

RosieVramPlan rosie_hw_plan_vram_offload(const RosieVramPlanInput *in) {
    RosieVramPlan out;
    memset(&out, 0, sizeof(out));
    if (!in) return out;

    uint64_t model_mb  = (in->model_file_bytes + (1024ULL * 1024ULL - 1ULL)) / (1024ULL * 1024ULL);
    uint64_t mmproj_mb = (in->mmproj_file_bytes + (1024ULL * 1024ULL - 1ULL)) / (1024ULL * 1024ULL);

    /* Estimate transformer layer count from GGUF size when caller doesn't know exact architecture count */
    int total_l = (int)in->total_layers;
    if (total_l <= 0) {
        if (model_mb <= 3200ULL)       total_l = 28;
        else if (model_mb <= 6500ULL)  total_l = 36;
        else if (model_mb <= 12500ULL) total_l = 44;
        else if (model_mb <= 23000ULL) total_l = 48; /* 15B-16B dense / 30B-A3B MoE */
        else                           total_l = 64; /* 32B+ dense */
    }
    out.total_layers = total_l;

    uint32_t n_ctx = (in->n_ctx >= 512u) ? in->n_ctx : 4096u;
    /* Conservative F16 KV + compute scratch estimate (NEVER assumes KV quantization!) */
    uint64_t kv_scratch_mb = 384ULL + ((uint64_t)n_ctx * 96ULL) / 1024ULL;
    if (kv_scratch_mb < 512ULL) kv_scratch_mb = 512ULL;
    /* Large multimodal models (>= 8 GiB + ViT mmproj) allocate ~1.2-1.6 GiB of extra Vulkan
     * compute/attention scratch on 4K image prefill; budget this headroom so partial-RAM
     * offloading never triggers 99% VRAM eviction thrashing! */
    if (mmproj_mb > 0ULL && model_mb >= 8000ULL) {
        kv_scratch_mb += 1280ULL;
    }

    /* 1. Explicit CPU-only mode */
    if (in->requested_layers == 0) {
        out.gpu_layers       = 0;
        out.ram_layers       = total_l;
        out.mmproj_on_gpu    = false;
        out.offloaded_to_ram = (model_mb > 0ULL);
        out.est_vram_used_mb = 0ULL;
        out.est_ram_used_mb  = model_mb + mmproj_mb + kv_scratch_mb;
        return out;
    }

    /* 2. Explicit full GPU offload (-1) OR RAM offloading explicitly disabled */
    if (in->requested_layers == ROSIE_GPU_LAYERS_ALL ||
        (in->requested_layers == ROSIE_GPU_LAYERS_AUTO && !in->allow_ram_offload)) {
        out.gpu_layers       = 999;
        out.ram_layers       = 0;
        out.mmproj_on_gpu    = true;
        out.offloaded_to_ram = false;
        out.est_vram_used_mb = model_mb + mmproj_mb + kv_scratch_mb;
        out.est_ram_used_mb  = 0ULL;
        return out;
    }

    /* 3. Explicit user-pinned GPU layer count (1..999) */
    if (in->requested_layers > 0) {
        int gl = in->requested_layers;
        if (gl >= total_l) {
            out.gpu_layers       = gl;
            out.ram_layers       = 0;
            out.mmproj_on_gpu    = true;
            out.offloaded_to_ram = false;
            out.est_vram_used_mb = model_mb + mmproj_mb + kv_scratch_mb;
            out.est_ram_used_mb  = 0ULL;
        } else {
            uint64_t gpu_w = (model_mb * (uint64_t)gl) / (uint64_t)total_l;
            out.gpu_layers       = gl;
            out.ram_layers       = total_l - gl;
            out.mmproj_on_gpu    = in->keep_mmproj_on_gpu;
            out.offloaded_to_ram = true;
            out.est_vram_used_mb = gpu_w + (out.mmproj_on_gpu ? mmproj_mb : 0ULL) + kv_scratch_mb;
            out.est_ram_used_mb  = (model_mb - gpu_w) + (out.mmproj_on_gpu ? 0ULL : mmproj_mb);
        }
        return out;
    }

    /* 4. Auto VRAM-aware RAM overflow (ROSIE_GPU_LAYERS_AUTO):
     *    - If model + mmproj + F16 KV fits inside (vram_free - reserve) -> 999 (100% GPU, 0ms penalty!)
     *    - Otherwise -> pin mmproj on GPU if space permits, put as many layers as fit in VRAM,
     *      and overflow ONLY the remaining layers cleanly into system RAM! */
    uint64_t reserve_mb = (in->vram_reserve_mb >= 256u) ? (uint64_t)in->vram_reserve_mb : 1024ULL;
    if (in->vram_free_mb <= reserve_mb + 256ULL) {
        /* Essentially no usable discrete VRAM -> safe pure-RAM fallback */
        out.gpu_layers       = 0;
        out.ram_layers       = total_l;
        out.mmproj_on_gpu    = false;
        out.offloaded_to_ram = (model_mb > 0ULL);
        out.est_vram_used_mb = 0ULL;
        out.est_ram_used_mb  = model_mb + mmproj_mb + kv_scratch_mb;
        return out;
    }

    uint64_t usable_mb = in->vram_free_mb - reserve_mb;
    bool mm_gpu = false;
    if (in->keep_mmproj_on_gpu && mmproj_mb > 0ULL) {
        if (mmproj_mb + kv_scratch_mb + 256ULL <= usable_mb) {
            mm_gpu = true;
        }
    } else if (mmproj_mb == 0ULL) {
        mm_gpu = true;
    }

    uint64_t fixed_gpu_mb = kv_scratch_mb + (mm_gpu ? mmproj_mb : 0ULL);
    if (usable_mb <= fixed_gpu_mb) {
        out.gpu_layers       = 0;
        out.ram_layers       = total_l;
        out.mmproj_on_gpu    = false;
        out.offloaded_to_ram = (model_mb > 0ULL);
        out.est_vram_used_mb = 0ULL;
        out.est_ram_used_mb  = model_mb + mmproj_mb + kv_scratch_mb;
        return out;
    }

    uint64_t weight_budget_mb = usable_mb - fixed_gpu_mb;
    if (model_mb <= weight_budget_mb) {
        /* Fits 100% in GPU VRAM with safety reserve intact -> full GPU! */
        out.gpu_layers       = 999;
        out.ram_layers       = 0;
        out.mmproj_on_gpu    = mm_gpu;
        out.offloaded_to_ram = false;
        out.est_vram_used_mb = model_mb + fixed_gpu_mb;
        out.est_ram_used_mb  = mm_gpu ? 0ULL : mmproj_mb;
        return out;
    }

    /* Partial GPU + RAM overflow: llama.cpp keeps output/norm tensors (~6% of model) on GPU too,
     * so subtract head overhead from weight_budget_mb and divide by true per-layer weight! */
    uint64_t head_overhead_mb = model_mb / 16ULL;
    uint64_t layer_budget_mb  = (weight_budget_mb > head_overhead_mb) ? (weight_budget_mb - head_overhead_mb) : 0ULL;
    double per_layer_mb       = (double)model_mb / (double)total_l;
    if (per_layer_mb < 1.0) per_layer_mb = 1.0;
    int fit_layers = (int)((double)layer_budget_mb / per_layer_mb);
    if (fit_layers < 0) fit_layers = 0;
    if (fit_layers >= total_l) fit_layers = total_l - 1;

    uint64_t gpu_w = head_overhead_mb + (uint64_t)((double)fit_layers * per_layer_mb + 0.5);
    if (gpu_w > model_mb) gpu_w = model_mb;
    out.gpu_layers       = fit_layers;
    out.ram_layers       = total_l - fit_layers;
    out.mmproj_on_gpu    = mm_gpu;
    out.offloaded_to_ram = true;
    out.est_vram_used_mb = gpu_w + fixed_gpu_mb;
    out.est_ram_used_mb  = (model_mb - gpu_w) + (mm_gpu ? 0ULL : mmproj_mb);
    return out;
}

char *rosie_hw_models_dir(void) {
    char *data = rosie_user_data_dir();
    char *dir  = rosie_fs_join3(data, "rosie", "models");
    free(data);
    return dir;
}

#ifndef _WIN32
static bool is_gguf_filename(const char *name) {
    if (!name || !*name) return false;
    size_t n = strlen(name);
    return (n > 5 && rosie_str_ieq(name + n - 5, ".gguf"));
}
#endif

uint64_t rosie_hw_models_disk_bytes(int *file_count_out) {
    if (file_count_out) *file_count_out = 0;
    char *dir = rosie_hw_models_dir();
    if (!dir) return 0;
    uint64_t total = 0;
    int count = 0;
#ifdef _WIN32
    char pattern[512];
    snprintf(pattern, sizeof(pattern), "%s\\*.gguf", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
                total += sz;
                count++;
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *de = NULL;
        while ((de = readdir(d)) != NULL) {
            if (!is_gguf_filename(de->d_name)) continue;
            char *full = rosie_fs_join(dir, de->d_name);
            if (full) {
                struct stat st;
                if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
                    total += (uint64_t)st.st_size;
                    count++;
                }
                free(full);
            }
        }
        closedir(d);
    }
#endif
    free(dir);
    if (file_count_out) *file_count_out = count;
    return total;
}

int rosie_hw_models_remove_local(uint64_t *freed_bytes_out) {
    if (freed_bytes_out) *freed_bytes_out = 0;
    char *dir = rosie_hw_models_dir();
    if (!dir) return 0;
    uint64_t freed = 0;
    int removed = 0;
#ifdef _WIN32
    char pattern[512];
    snprintf(pattern, sizeof(pattern), "%s\\*.gguf", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | (uint64_t)fd.nFileSizeLow;
                char *full = rosie_fs_join(dir, fd.cFileName);
                if (full && rosie_fs_unlink(full)) {
                    freed += sz;
                    removed++;
                }
                free(full);
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *d = opendir(dir);
    if (d) {
        struct dirent *de = NULL;
        while ((de = readdir(d)) != NULL) {
            if (!is_gguf_filename(de->d_name)) continue;
            char *full = rosie_fs_join(dir, de->d_name);
            if (full) {
                struct stat st;
                uint64_t sz = (stat(full, &st) == 0 && S_ISREG(st.st_mode)) ? (uint64_t)st.st_size : 0;
                if (rosie_fs_unlink(full)) {
                    freed += sz;
                    removed++;
                }
                free(full);
            }
        }
        closedir(d);
    }
#endif
    free(dir);
    if (freed_bytes_out) *freed_bytes_out = freed;
    return removed;
}
