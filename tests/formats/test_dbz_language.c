/* FR : Teste la langue automatique des versions europeennes et les messages sur l'image (DEC-199, DEC-202). */
#include "dbz_budokai/dbz_language.c"
#include "host/ps2_toast.h"

static int fails;
#define CHECK(x) do { if (!(x)) { ++fails; fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static uint8_t* ram;
static void put32(uint32_t a, uint32_t v) { memcpy(ram + a, &v, 4); }

/* a made-up start screen: listens from VBLANK `from`; a press moves once.
 * Returns the language confirmed, -1 when the screen was left to the player */
static int play(Ps2Ctx* c, const BuildL* b, unsigned from) {
    uint32_t cur = 0;
    uint16_t was = 0;
    put32(b->cursor, 0);
    for (unsigned n = 0; n < 2000; ++n) {
        dbz_language_vblank(c);
        if (!dbz_language_busy()) return -1;
        const uint16_t now = dbz_language_buttons(), edge = (uint16_t)(now & ~was);
        was = now;
        if (n < from) continue;
        if (edge & PAD_DOWN) cur = (cur + 1) % 5;
        put32(b->cursor, cur);
        if (edge & PAD_CROSS) {
            if (b == &builds[0]) memcpy(ram + b->chosen, names1[cur], 4); /* ISSUE-168 */
            else put32(b->chosen, cur + (uint32_t)b->base);
            for (int i = 0; i < 200; ++i) dbz_language_vblank(c);
            CHECK(!dbz_language_busy() && dbz_language_buttons() == 0);
            return (int)cur;
        }
    }
    return -2;
}

static void toasts(void) {
    const uint32_t* px = NULL;
    uint32_t stride = 0, r[4];
    static const uint32_t size[4][2] = {{512, 224}, {640, 480}, {1920, 1080}, {3840, 2160}};
    int16_t s[2 * 512] = {0};
    CHECK(!ps2_toast_overlay(NULL, 0, 640, 480, &px, &stride, r) && !ps2_toast_sounding());
    for (int i = 0; i < 4; ++i) {
        ps2_toast_aspect(i % 3);
        ps2_toast_trophy("L'éveil du Super Saiyan, et un nom bien trop long pour tenir dans le panneau", i);
        int shown = 0;
        for (int n = 0; n < 400; ++n) {
            if (!ps2_toast_overlay(NULL, 0, size[i][0], size[i][1], &px, &stride, r)) continue;
            ++shown;
            CHECK(r[0] + r[2] <= size[i][0] && r[1] + r[3] <= size[i][1] && r[2] <= stride && r[2] && r[3]);
            CHECK(px[(size_t)(r[3] - 1) * stride + r[2] - 1] >> 24 == 0x80);
        }
        CHECK(shown == 240);
        CHECK(ps2_toast_sounding());
        int peak = 0, blocks = 0;
        while (ps2_toast_mix(s, 512) && blocks < 1000) {
            for (int k = 0; k < 1024; ++k) { if (abs(s[k]) > peak) peak = abs(s[k]); s[k] = 0; }
            ++blocks;
        }
        CHECK(peak > 2000 && peak < 16000 && blocks > 100 && blocks < 130);
    }
    const char* const l[2] = {"Quitter le jeu ?", "Croix : oui"};
    ps2_toast_panel(l, 2, 1);
    CHECK(ps2_toast_overlay(NULL, 1, 640, 480, &px, &stride, r) && r[0] == (640 - r[2]) / 2);
    ps2_toast_panel(NULL, 0, 0);
    CHECK(!ps2_toast_overlay(NULL, 1, 640, 480, &px, &stride, r));
}

int main(void) {
    CHECK(dbz_language_pick("FR", "en-US") == DBZ_LANG_FR);
    CHECK(dbz_language_pick("US", "en-US") == DBZ_LANG_EN && dbz_language_pick("GB", "") == DBZ_LANG_EN);
    CHECK(dbz_language_pick("DE", "") == DBZ_LANG_DE && dbz_language_pick("IT", "") == DBZ_LANG_IT && dbz_language_pick("MX", "") == DBZ_LANG_ES);
    CHECK(dbz_language_pick("BE", "nl-BE,fr-BE") == DBZ_LANG_FR && dbz_language_pick("CH", "de-CH") == DBZ_LANG_DE);
    CHECK(dbz_language_pick("JP", "ja-JP") == DBZ_LANG_EN && dbz_language_pick("", "") == DBZ_LANG_EN);
    CHECK(dbz_language_pick("", "fil-PH,it") == DBZ_LANG_IT && dbz_language_pick(NULL, NULL) == DBZ_LANG_EN);

    static Ps2Ctx c;
    ram = calloc(1, PS2_RAM_SIZE);
    if (!ram) return 2;
    c.ram = ram;
    CHECK(!dbz_language_install(NULL, NULL, "FR", "") && !dbz_language_install("Budokai 2, JAP", NULL, "FR", ""));
    static const char* const in[5] = {"GB", "FR", "DE", "IT", "ES"};
    (void)remove("./language.txt");
    for (size_t b = 0; b < sizeof builds / sizeof builds[0]; ++b)
        for (int l = 0; l < 5; ++l)
            for (unsigned from = 0; from < 200; from += 37) {
                CHECK(dbz_language_install(builds[b].name, NULL, in[l], ""));
                CHECK(play(&c, &builds[b], from) == l);
            }
    /* a screen that never answers is left to the player */
    CHECK(dbz_language_install(builds[0].name, NULL, "FR", ""));
    CHECK(play(&c, &builds[0], 5000) == -1);
    /* the choice made in the options is kept */
    CHECK(dbz_language_install(builds[2].name, ".", "FR", ""));
    CHECK(play(&c, &builds[2], 50) == DBZ_LANG_FR);
    put32(builds[2].chosen, 0x0106); /* passing through another one; the next byte is another setting */
    for (int i = 0; i < 20; ++i) dbz_language_vblank(&c);
    put32(builds[2].chosen, 0x0104);
    for (int i = 0; i < 200; ++i) dbz_language_vblank(&c);
    CHECK(dbz_language_install(builds[2].name, ".", "FR", ""));
    CHECK(play(&c, &builds[2], 50) == DBZ_LANG_DE);
    (void)remove("./language.txt");
    toasts();
    printf("dbz-language: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
