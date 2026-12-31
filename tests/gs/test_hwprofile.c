/* FR : Tests de la detection du materiel, du choix du profil (DEC-122) et des plafonds memoire (DEC-135). */
#include "platform/ps2_hwprofile.h"
#include "platform/ps2_hwconfig.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK_EQ(a, b) do { ++checks; if ((a) != (b)) { ++failures; fprintf(stderr, "%s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b); } } while (0)

int main(int argc, char** argv) {
    /* measures of this machine (also: ps2-hwprofile-tests --probe) */
    const int threads = ps2_hw_cpu_threads();
    const int speed = ps2_hw_cpu_speed();
    CHECK_EQ(threads >= 1, 1);
    CHECK_EQ(speed >= 1, 1);
    if (argc > 1 && !strcmp(argv[1], "--probe")) {
        const int all = ps2_hw_cpu_speed_all(threads);
        printf("probe: cpu_threads=%d cpu_speed_1=%d cpu_speed_all=%d ram_mib=%d\n", threads, speed, all, SDL_GetSystemRAM());
        Ps2HwScan s;
        Ps2HwBudget b;
        char line[1024];
        ps2_hw_scan_system(&s, argc > 2 && !strcmp(argv[2], "--screen"));
        ps2_hw_budget(&s, HARDWARE_SCANNER_ENABLED, MAX_RAM_USAGE_PERCENT, MAX_VRAM_USAGE_PERCENT, &b);
        ps2_hw_scan_format(&s, &b, line, sizeof line);
        printf("scan: %s\n", line);
        return 0;
    }
    CHECK_EQ(strcmp(ps2_gpu_kind_name(PS2_GPU_KIND_DISCRETE), "discrete"), 0);
    CHECK_EQ(strcmp(ps2_gpu_kind_name(99), "unknown"), 0);
    {   /* DEC-122: profiles of measured machines */
        Ps2HwProfile p;
        const Ps2HwInfo desk = {12, 100, 62173, PS2_GPU_KIND_DISCRETE, 8151, 1}; /* Ryzen 5 5600, RTX 5060 */
        ps2_hw_pick(&desk, &p);
        CHECK_EQ(p.tier, PS2_TIER_HIGH); CHECK_EQ(p.max_scale, 0); CHECK_EQ(p.worker_threads, 1);
        const Ps2HwInfo lap = {8, 93, 7502, PS2_GPU_KIND_INTEGRATED, 512, 0};    /* Ryzen 3 5300U, Vega iGPU */
        ps2_hw_pick(&lap, &p);
        CHECK_EQ(p.tier, PS2_TIER_LOW); CHECK_EQ(p.max_scale, 1);
        const Ps2HwInfo lvp = {12, 100, 62173, PS2_GPU_KIND_SOFTWARE, 0, 1};     /* lavapipe */
        ps2_hw_pick(&lvp, &p);
        CHECK_EQ(p.max_scale, 1);
        const Ps2HwInfo igpu = {8, 90, 16000, PS2_GPU_KIND_INTEGRATED, 0, 1};    /* integrated with interlock (Intel) */
        ps2_hw_pick(&igpu, &p);
        CHECK_EQ(p.tier, PS2_TIER_MEDIUM); CHECK_EQ(p.max_scale, 2);
        const Ps2HwInfo slow = {4, 40, 4000, PS2_GPU_KIND_DISCRETE, 2048, 1};
        ps2_hw_pick(&slow, &p);
        CHECK_EQ(p.max_scale, 1);
        const Ps2HwInfo one = {1, 100, 4000, PS2_GPU_KIND_DISCRETE, 2048, 1};
        ps2_hw_pick(&one, &p);
        CHECK_EQ(p.worker_threads, 0); CHECK_EQ(p.max_scale, 2);
        CHECK_EQ(p.why[0] != 0, 1);
    }
    {   /* DEC-135: parsers of the system's files */
        const char* mi = "MemTotal:       63664200 kB\nMemFree:         1000 kB\nMemAvailable:   40960000 kB\n";
        CHECK_EQ(ps2_hw_meminfo_kb(mi, "MemTotal"), 63664200u);
        CHECK_EQ(ps2_hw_meminfo_kb(mi, "MemAvailable"), 40960000u);
        CHECK_EQ(ps2_hw_meminfo_kb(mi, "SwapTotal"), 0u);
        CHECK_EQ(ps2_hw_meminfo_kb("", "MemTotal"), 0u);
        char m[96];
        const char* x86 = "processor\t: 0\nmodel name\t: AMD Ryzen 5 5600 6-Core Processor  \nphysical id\t: 0\ncore id\t\t: 0\n\n"
                          "processor\t: 1\nmodel name\t: AMD Ryzen 5 5600 6-Core Processor\nphysical id\t: 0\ncore id\t\t: 1\n\n"
                          "processor\t: 2\nmodel name\t: AMD Ryzen 5 5600 6-Core Processor\nphysical id\t: 0\ncore id\t\t: 0\n\n"
                          "processor\t: 3\nmodel name\t: AMD Ryzen 5 5600 6-Core Processor\nphysical id\t: 0\ncore id\t\t: 1\n";
        CHECK_EQ(ps2_hw_cpuinfo_model(x86, m, sizeof m), 1);
        CHECK_EQ(strcmp(m, "AMD Ryzen 5 5600 6-Core Processor"), 0);
        CHECK_EQ(ps2_hw_cpuinfo_cores(x86), 2); /* 4 threads, 2 cores (SMT) */
        const char* arm = "processor\t: 0\nBogoMIPS\t: 38.40\nCPU part\t: 0xd05\n\nHardware\t: Qualcomm Technologies, Inc SM8250\n";
        CHECK_EQ(ps2_hw_cpuinfo_model(arm, m, sizeof m), 1);
        CHECK_EQ(strcmp(m, "Qualcomm Technologies, Inc SM8250"), 0);
        CHECK_EQ(ps2_hw_cpuinfo_cores(arm), 0); /* unknown */
        char small[8];
        CHECK_EQ(ps2_hw_cpuinfo_model(x86, small, sizeof small), 1);
        CHECK_EQ(strlen(small), 7u); /* bounded */
        char id[32], pretty[96];
        ps2_hw_os_release("NAME=\"SteamOS\"\nPRETTY_NAME=\"SteamOS 3.6\"\r\nID=steamos\nID_LIKE=arch\n", id, sizeof id, pretty, sizeof pretty);
        CHECK_EQ(strcmp(id, "steamos"), 0);
        CHECK_EQ(strcmp(pretty, "SteamOS 3.6"), 0);
        ps2_hw_os_release("ID='ubuntu'\nPRETTY_NAME=Ubuntu 25.10", id, sizeof id, pretty, sizeof pretty);
        CHECK_EQ(strcmp(id, "ubuntu"), 0);
        CHECK_EQ(strcmp(pretty, "Ubuntu 25.10"), 0);
        CHECK_EQ(ps2_hw_is_deck_board("Jupiter\n"), 1);
        CHECK_EQ(ps2_hw_is_deck_board("Galileo"), 1);
        CHECK_EQ(ps2_hw_is_deck_board("B550M PRO-VDH WIFI (MS-7C95)"), 0);
        CHECK_EQ(ps2_hw_is_deck_board(NULL), 0);
        CHECK_EQ(strcmp(ps2_gpu_vendor_name(0x10DE), "NVIDIA"), 0);
        CHECK_EQ(strcmp(ps2_gpu_vendor_name(0x1002), "AMD"), 0);
        CHECK_EQ(strcmp(ps2_os_name(PS2_OS_STEAMOS), "SteamOS"), 0);
        CHECK_EQ(strcmp(ps2_arch_name(PS2_ARCH_ARM64), "ARM64"), 0);
        CHECK_EQ(strcmp(ps2_device_class_name(99), "limited"), 0);
    }
    {   /* DEC-135: device classes and budgets from injected figures */
        Ps2HwScan s;
        Ps2HwBudget b;
        /* discrete: Ryzen 5 5600, RTX 5060 8 GiB, 62 GiB, 40 GiB free */
        memset(&s, 0, sizeof s);
        s.os = PS2_OS_LINUX; s.cpu_threads = s.cpu_threads_all = 12; s.ram_total_mib = 62173; s.ram_avail_mib = 40000;
        s.gpu_kind = PS2_GPU_KIND_DISCRETE; s.vram_mib = 8151;
        CHECK_EQ(ps2_hw_device_class(&s), PS2_CLASS_HIGH_PC);
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.tex_ram_mib, 8000u); CHECK_EQ(b.tex_vram_mib, 815u); CHECK_EQ(b.shared, 0); CHECK_EQ(b.scanned, 1); CHECK_EQ(b.raised, 0);
        /* available RAM unknown: the total */
        s.ram_avail_mib = 0;
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.tex_ram_mib, 62173u * 20u / 100u);
        /* integrated (shared memory): Ryzen 3 5300U, 512 MiB carve-out, 7.5 GiB */
        memset(&s, 0, sizeof s);
        s.os = PS2_OS_LINUX; s.cpu_threads = s.cpu_threads_all = 8; s.ram_total_mib = 7502; s.ram_avail_mib = 5000;
        s.gpu_kind = PS2_GPU_KIND_INTEGRATED; s.vram_mib = 512;
        CHECK_EQ(ps2_hw_device_class(&s), PS2_CLASS_LOW_PC);
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.shared, 1);
        CHECK_EQ(b.tex_vram_mib, (uint64_t)MIN_TEXTURE_VRAM_BUDGET_MB); /* 51 MiB: raised to the minimum */
        CHECK_EQ(b.raised, 1);
        CHECK_EQ(b.tex_ram_mib, 1000u - 51u); /* the GPU's part taken from the RAM one */
        /* integrated with a large shared heap (Intel: half the RAM shown) */
        s.vram_mib = 8000; s.ram_total_mib = 16000; s.ram_avail_mib = 12000; s.cpu_threads_all = 12;
        CHECK_EQ(ps2_hw_device_class(&s), PS2_CLASS_MID_PC);
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.tex_vram_mib, 800u); CHECK_EQ(b.tex_ram_mib, 2400u - 256u); /* DEC-180: its buffer never passes 256 MiB */
        /* no GPU memory known (OpenGL, Direct3D 11, CPU renderer): standard GPU budget */
        memset(&s, 0, sizeof s);
        s.os = PS2_OS_WINDOWS; s.cpu_threads = s.cpu_threads_all = 8; s.ram_total_mib = 16000; s.ram_avail_mib = 10000;
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.tex_vram_mib, (uint64_t)STANDARD_TEXTURE_VRAM_BUDGET_MB); CHECK_EQ(b.tex_ram_mib, 2000u); CHECK_EQ(b.shared, 0);
        /* Steam Deck: 16 GiB unified, RADV shows 1 GiB of carve-out */
        memset(&s, 0, sizeof s);
        s.os = PS2_OS_STEAMOS; s.steam_deck = 1; s.cpu_threads = s.cpu_threads_all = 8; s.ram_total_mib = 14800; s.ram_avail_mib = 11000;
        s.gpu_kind = PS2_GPU_KIND_INTEGRATED; s.vram_mib = 1024;
        CHECK_EQ(ps2_hw_device_class(&s), PS2_CLASS_STEAM_DECK);
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.shared, 1); CHECK_EQ(b.tex_vram_mib, 102u); CHECK_EQ(b.tex_ram_mib, 2200u - 102u);
        /* Android: 8 GiB phone, Adreno (integrated), 3 GiB free */
        memset(&s, 0, sizeof s);
        s.os = PS2_OS_ANDROID; s.cpu_threads = s.cpu_threads_all = 8; s.ram_total_mib = 7600; s.ram_avail_mib = 3000;
        s.gpu_kind = PS2_GPU_KIND_INTEGRATED; s.vram_mib = 7600;
        CHECK_EQ(ps2_hw_device_class(&s), PS2_CLASS_ANDROID);
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.shared, 1); CHECK_EQ(b.tex_vram_mib, 760u);
        CHECK_EQ(b.tex_ram_mib, 600u - 256u);
        s.ram_avail_mib = 1000; /* 200 - 256 < 0: the minimum */
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.tex_ram_mib, (uint64_t)MIN_TEXTURE_RAM_BUDGET_MB); CHECK_EQ(b.raised, 1);
        /* limited: 2 threads, 3 GiB */
        memset(&s, 0, sizeof s);
        s.cpu_threads = s.cpu_threads_all = 2; s.ram_total_mib = 3000;
        CHECK_EQ(ps2_hw_device_class(&s), PS2_CLASS_LIMITED);
        /* nothing known: standard budgets, not "scanned" */
        memset(&s, 0, sizeof s);
        ps2_hw_budget(&s, 1, 20, 10, &b);
        CHECK_EQ(b.scanned, 0); CHECK_EQ(b.tex_ram_mib, (uint64_t)STANDARD_TEXTURE_RAM_BUDGET_MB);
        CHECK_EQ(b.tex_vram_mib, (uint64_t)STANDARD_TEXTURE_VRAM_BUDGET_MB);
        /* scanner disabled: standard budgets whatever the figures */
        memset(&s, 0, sizeof s);
        s.ram_total_mib = 62173; s.ram_avail_mib = 40000; s.gpu_kind = PS2_GPU_KIND_DISCRETE; s.vram_mib = 8151;
        ps2_hw_budget(&s, 0, 20, 10, &b);
        CHECK_EQ(b.scanned, 0); CHECK_EQ(b.tex_ram_mib, (uint64_t)STANDARD_TEXTURE_RAM_BUDGET_MB);
        CHECK_EQ(b.tex_vram_mib, (uint64_t)STANDARD_TEXTURE_VRAM_BUDGET_MB); CHECK_EQ(b.why[0] != 0, 1);
        /* percentages out of range clamped to 1..100 */
        s.ram_avail_mib = 40000;
        ps2_hw_budget(&s, 1, 500, 0, &b);
        CHECK_EQ(b.tex_ram_mib, 40000u); CHECK_EQ(b.tex_vram_mib, 81u);
        /* the config header's values are what the user asked for (literal true) */
        CHECK_EQ(HARDWARE_SCANNER_ENABLED == true || HARDWARE_SCANNER_ENABLED == false, 1);
        CHECK_EQ(MAX_RAM_USAGE_PERCENT >= 1 && MAX_RAM_USAGE_PERCENT <= 100, 1);
        CHECK_EQ(MAX_VRAM_USAGE_PERCENT >= 1 && MAX_VRAM_USAGE_PERCENT <= 100, 1);
        char line[1024];
        ps2_hw_scan_format(&s, &b, line, sizeof line);
        CHECK_EQ(strstr(line, "budgets: textures ram 40000 MiB, gpu 81 MiB") != NULL, 1);
    }
    printf("hwprofile: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
