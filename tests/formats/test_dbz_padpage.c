/* FR : Teste la page « Manette PC », le choix des sons pour le haut-parleur et les commandes des manettes (DEC-214 a DEC-216). */
#include "dbz_budokai/dbz_padpage.c"
#include "platform/ps2_pad_speaker.h"

static int fails;
#define CHECK(x) do { if (!(x)) { ++fails; fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

/* the page of the game asks nothing of the language here */
int dbz_language_shown(const Ps2Ctx* c) { (void)c; return -1; }

static char m_title[96], m_value[4][64];
static int m_rows, m_cur;
static void menu(const char* title, const char* const* label, const char* const* value, int n, int cur, const char* foot) {
    (void)label; (void)foot;
    snprintf(m_title, sizeof m_title, "%s", title ? title : "");
    m_rows = n;
    m_cur = cur;
    for (int i = 0; i < n; ++i) snprintf(m_value[i], sizeof m_value[i], "%s", value[i]);
}
static void none(Ps2Ctx* c) { (void)c; }
static uint16_t press(uint16_t b) {
    int ours;
    const uint16_t r = dbz_padpage_pad(b, 0, 0x80, 0x80, &ours);
    (void)dbz_padpage_pad(0, 0, 0x80, 0x80, &ours);
    return r;
}

int main(void) {
    static Ps2Ctx c;
    c.ram = calloc(1, PS2_RAM_SIZE);
    const DbzPadPageHost h = {menu};
    const char* file = "padpage-test.ini";
    remove(file);
    int ours, mark, cut;

    /* unknown code: nothing wrapped, the settings still there */
    CHECK(!dbz_padpage_install(&c, &h, "Budokai 3, PAL", file, DBZ_LANG_FR));
    CHECK(dbz_padpage_type() == -1 && dbz_padpage_techniques() == 60 && dbz_padpage_radar() == 1);
    CHECK(press(PS2_DS2_L1 | PS2_DS2_CROSS) == (PS2_DS2_L1 | PS2_DS2_CROSS));

    /* the page alive */
    orig = none;
    host = h;
    page(&c);
    dbz_padpage_vblank(&c, DBZ_PAD_XBOX360, 0, 0, 0);
    CHECK(!strcmp(m_title, "START : Manette PC") && m_rows == 0);
    dbz_padpage_vblank(&c, DBZ_PAD_KEYBOARD, 0, 0, 'Q');
    CHECK(!strcmp(m_title, "Q : Manette PC"));
    CHECK(press(PS2_DS2_CROSS) == PS2_DS2_CROSS);
    CHECK(press(PS2_DS2_L1) == PS2_DS2_L1 && !open_); /* DEC-222: L1 is the game's again */
    dbz_padpage_vblank(&c, DBZ_PAD_KEYBOARD, 0, 0, 0);
    CHECK(!strcmp(m_title, "Entrée : Manette PC"));
    dbz_padpage_vblank(&c, DBZ_PAD_XBOX, 0, 0, 0);
    CHECK(!strcmp(m_title, "Menu : Manette PC"));
    /* a touchpad: it opens and closes, START stays the game's */
    dbz_padpage_vblank(&c, DBZ_PAD_PS5, 0, 1, 0);
    CHECK(!strcmp(m_title, "Pavé tactile : Manette PC"));
    CHECK(press(PS2_DS2_START) == PS2_DS2_START && !open_);
    CHECK(dbz_padpage_pad(0, 1, 0x80, 0x80, &ours) == 0 && ours && open_);
    CHECK(dbz_padpage_pad(0, 1, 0x80, 0x80, &ours) == 0 && open_); /* held: once */
    (void)dbz_padpage_pad(0, 0, 0x80, 0x80, &ours);
    (void)dbz_padpage_pad(0, 1, 0x80, 0x80, &ours);
    CHECK(!open_);
    (void)dbz_padpage_pad(0, 0, 0x80, 0x80, &ours);
    /* without: START */
    dbz_padpage_vblank(&c, DBZ_PAD_XBOX, 0, 0, 0);
    CHECK(press(PS2_DS2_START) == 0 && open_);
    page(&c);
    dbz_padpage_vblank(&c, DBZ_PAD_PS5, 1, 1, 0);
    CHECK(m_rows == 3 && m_cur == 0 && !strcmp(m_value[0], "Auto (DualSense)") && !strcmp(m_value[1], "60 %"));
    for (int i = 0; i < 3; ++i) CHECK(press(PS2_DS2_RIGHT) == 0);
    CHECK(dbz_padpage_type() == DBZ_PAD_PS4);
    for (int i = 0; i < 4; ++i) press(PS2_DS2_LEFT); /* past Auto: the last of the list */
    CHECK(dbz_padpage_type() == DBZ_PAD_ORIGINAL);
    press(PS2_DS2_RIGHT);
    CHECK(dbz_padpage_type() == -1);
    press(PS2_DS2_DOWN);
    for (int i = 0; i < 9; ++i) press(PS2_DS2_LEFT);
    CHECK(dbz_padpage_techniques() == 0);
    press(PS2_DS2_DOWN);
    press(PS2_DS2_LEFT);
    CHECK(dbz_padpage_radar() == 0 && !dbz_padpage_speaker_wanted());
    /* the button that closes is not seen by the game before its release */
    CHECK(dbz_padpage_pad(PS2_DS2_TRIANGLE, 0, 0x80, 0x80, &ours) == 0 && ours && !open_);
    CHECK(dbz_padpage_pad(PS2_DS2_TRIANGLE, 0, 0x80, 0x80, &ours) == 0 && !ours);
    CHECK(dbz_padpage_pad(0, 0, 0x80, 0x80, &ours) == 0 && press(PS2_DS2_TRIANGLE) == PS2_DS2_TRIANGLE);
    /* kept */
    techniques = 60; radar = 1; type_ = 0;
    load();
    CHECK(techniques == 0 && radar == 0 && type_ == 0);
    /* Budokai 1 and 2: START is their only way out of the page: the second press gives it */
    game = 2;
    open_ = 0;
    page(&c);
    dbz_padpage_vblank(&c, DBZ_PAD_XBOX360, 0, 0, 0);
    CHECK(!strcmp(m_title, "START : Manette PC   (2 fois : quitter)"));
    CHECK(press(PS2_DS2_START) == 0 && open_);
    CHECK(dbz_padpage_pad(PS2_DS2_START, 0, 0x80, 0x80, &ours) == PS2_DS2_START && !ours && !open_);
    CHECK(dbz_padpage_pad(PS2_DS2_START, 0, 0x80, 0x80, &ours) == PS2_DS2_START && !open_); /* held: still the game's */
    (void)dbz_padpage_pad(0, 0, 0x80, 0x80, &ours);
    CHECK(press(PS2_DS2_START) == 0 && open_); /* opens again */
    CHECK(press(PS2_DS2_TRIANGLE) == 0 && !open_); /* closes, the page stays */
    dbz_padpage_vblank(&c, DBZ_PAD_PS4, 0, 1, 0);
    CHECK(!strcmp(m_title, "Pavé tactile : Manette PC"));
    game = 3;
    /* the page left: no panel */
    for (int i = 0; i < 9; ++i) dbz_padpage_vblank(&c, 0, 0, 0, 0);
    CHECK(!m_title[0]);

    /* damaged file: the values stay in their range */
    FILE* f = fopen(file, "w");
    fputs("type = nothing\ntechniques = 9999\nradar = 1\n", f);
    fclose(f);
    techniques = 60;
    load();
    CHECK(type_ == 0 && techniques == 60 && radar == 1);
    remove(file);

    /* techniques: the first fighter's only, in a fight only */
    CHECK(!dbz_padpage_note(12, 42, &mark, &cut));
    CHECK(!dbz_padpage_note(11, 39, &mark, &cut));
    CHECK(dbz_padpage_note(12, 42, &mark, &cut) == 1 && mark);
    CHECK(dbz_padpage_note(11, 27, &mark, &cut) == 1 && !dbz_padpage_note(11, 2, &mark, &cut));
    CHECK(!dbz_padpage_note(12, 39, &mark, &cut));
    CHECK(!dbz_padpage_note(13, 43, &mark, &cut) && !dbz_padpage_note(11, 27, &mark, &cut));
    /* radar: only while its dial is drawn */
    c.gpr[28][0] = 0x500000u;
    dial_gp = -0x7438;
    for (int i = 0; i < 20; ++i) dbz_padpage_vblank(&c, 0, 0, 0, 0);
    CHECK(!dbz_padpage_note(1, 10, &mark, &cut));
    c.ram[0x500000 - 0x7438] = 1;
    dbz_padpage_vblank(&c, 0, 0, 0, 0);
    CHECK(dbz_padpage_note(1, 10, &mark, &cut) == 2 && !cut);
    CHECK(dbz_padpage_note(10, 17, &mark, &cut) == 2 && cut == 2);
    radar = 0;
    CHECK(!dbz_padpage_note(1, 10, &mark, &cut) && !dbz_padpage_note(10, 17, &mark, &cut));

#ifdef TEST_PAD_SPEAKER
    uint8_t r[64];
    CHECK(ps2_pad_speaker_ds4_report(r) == 32 && r[0] == 5 && r[1] == 0xf0 && r[22] && !r[4] && !r[6]);
    CHECK(ps2_pad_speaker_ds5_effect(r) == 47 && r[0] == 0xa0 && r[5] == 0x64 && r[7] == 0x30 && !r[2] && !r[3]);
    CHECK(!ps2_pad_speaker_poll(0, 1));
    ps2_pad_speaker_close();
#endif
    free(c.ram);
    printf("%s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
