/* FR : Trophées : suit la progression du jeu en mémoire et note ceux obtenus pour le lanceur (DEC-194). */
/* See dbz_trophies.h. The addresses come from the static analysis of each
 * build (docs/games/DBZ_TROPHIES.md). */
#include "dbz_budokai/dbz_trophies.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* same order as the ids below */
enum { /* Budokai 1 */
    T1_EP0, T1_EP1, T1_EP2, T1_EP6, T1_EP7, T1_EP9, T1_EP13, T1_EP16, T1_EP17, T1_EP19, T1_EP25, T1_EP28,
    T1_CUP1, T1_CUP2, T1_CUP3, T1_EARTH, T1_FRIEZA, T1_CYBORG, T1_SATAN, T1_COUNT
};
enum { /* Budokai 2 */
    T2_STORY1, T2_STORY4, T2_STORY8, T2_STORY_END, T2_CUP1, T2_CUP2, T2_CUP3, T2_CUP10,
    T2_EARTH, T2_GOHAN, T2_SAIYAN, T2_FRIEZA, T2_CYBORG, T2_BUU, T2_ALL, T2_MODE, T2_COUNT
};
enum { /* Budokai 3 */
    T3_GOKU, T3_GOHAN_KID, T3_GOHAN_TEEN, T3_GOHAN, T3_VEGETA, T3_KRILLIN, T3_PICCOLO, T3_TIEN, T3_YAMCHA, T3_UUB, T3_BROLY,
    T3_CUP1, T3_CUP2, T3_CUP3, T3_CELL, T3_FAM_GOKU, T3_FAM_VEGETA, T3_EARTH, T3_FRIEZA, T3_CYBORG, T3_BUU, T3_FIERCE, T3_ARENA, T3_COUNT
};
static const char* const ids1[T1_COUNT] = {
    "b1_ep_raditz", "b1_ep_training", "b1_ep_saibamen", "b1_saga_saiyan", "b1_ep_namek", "b1_ep_recovery", "b1_ep_super_saiyan",
    "b1_saga_namek", "b1_ep_illness", "b1_ep_fusion", "b1_ep_super_saiyan2", "b1_saga_cyborg",
    "b1_cup_novice", "b1_cup_adept", "b1_cup_master", "b1_team_earth", "b1_team_frieza", "b1_team_cyborg", "b1_legend_satan"};
static const char* const ids2[T2_COUNT] = {
    "b2_story_first", "b2_story_half", "b2_story_last", "b2_story_end", "b2_cup_novice", "b2_cup_adept", "b2_cup_master", "b2_cup_ten",
    "b2_team_earth", "b2_gohan", "b2_team_saiyan", "b2_team_frieza", "b2_team_cyborg", "b2_team_buu", "b2_all_fighters", "b2_new_mode"};
static const char* const ids3[T3_COUNT] = {
    "b3_dw_goku", "b3_dw_gohan_kid", "b3_dw_gohan_teen", "b3_dw_gohan", "b3_dw_vegeta", "b3_dw_krillin", "b3_dw_piccolo", "b3_dw_tien",
    "b3_dw_yamcha", "b3_dw_uub", "b3_dw_broly", "b3_cup_novice", "b3_cup_adept", "b3_cup_master", "b3_cup_cell",
    "b3_family_goku", "b3_family_vegeta", "b3_team_earth", "b3_team_frieza", "b3_team_cyborg", "b3_team_buu", "b3_fierce", "b3_arena"};
#include "dbz_budokai/dbz_trophy_names.inc"
#define MAX_TROPHIES 32

typedef struct Code { uint32_t lo, hi; uint64_t fnv; } Code;
typedef struct Follow {
    int game;
    const char* name;
    Code code[3]; /* the functions the addresses come from */
    /* Budokai 1 */
    uint32_t opened;   /* 3 words, one bit per episode opened (saga order) */
    uint32_t episode;  /* the episode being played, 0 .. 28 */
    uint32_t fighters; /* 1: one byte per slot of the character select; 2, 3: 64-bit mask by character number */
    uint32_t satan;    /* != 0: Legend of Hercule unlocked */
    uint32_t level;    /* level of the tournament (s8), 0 .. 2 */
    uint32_t f_result; /* script command of the scenes: (a1 + 0x2c) -> { parameter, state } */
    uint32_t f_prize;  /* the prize of the tournament (a task: a0 + 0x1c is its next function) */
    /* Budokai 2 */
    uint32_t cups;     /* tournaments won: 2: 3 words, 3: 4 bytes (Novice, Adept, Advanced, Cell Games) */
    uint32_t chapter;  /* chapter of the story being played (s8), -1: none */
    uint32_t f_end;    /* script command of the end of the story (a0 + 0x40: state), or 0 */
    uint32_t stories;  /* u16: stories finished, or 0 */
    uint32_t mode;     /* != 0: the additional mode of the main menu */
    /* Budokai 3 */
    uint32_t worlds;   /* 2 bits per character: Dragon Universe finished */
} Follow;

static const Follow follow[] = {
    {.game = 1, .name = "Budokai, PAL", .code = {{0x0015e770u, 0x0015e7a0u, 0x98f71f11593d7a7dull}, {0x00228fb0u, 0x002290c0u, 0x1bc9c7a6c5c990cdull}},
     .opened = 0x005e9d08u, .episode = 0x005ea03cu, .fighters = 0x005e9d2cu, .satan = 0x005e9cf8u, .level = 0x005ec597u,
     .f_result = 0x0015e770u, .f_prize = 0x00228fb0u},
    {.game = 1, .name = "Budokai, US", .code = {{0x0015e480u, 0x0015e4b0u, 0x81d89e5c24204ec5ull}, {0x00226ec0u, 0x00226fd0u, 0x882354174582615eull}},
     .opened = 0x005e6068u, .episode = 0x005e639cu, .fighters = 0x005e608cu, .satan = 0x005e6058u, .level = 0x005e8917u,
     .f_result = 0x0015e480u, .f_prize = 0x00226ec0u},
    {.game = 1, .name = "Dragon Ball Z, JAP", .code = {{0x0015e570u, 0x0015e5a0u, 0xc5eb9efc83a99a79ull}, {0x00226f70u, 0x00227080u, 0x0123d1588d3a4186ull}},
     .opened = 0x005e7c68u, .episode = 0x005e7f9cu, .fighters = 0x005e7c8cu, .satan = 0x005e7c58u, .level = 0x005ea517u,
     .f_result = 0x0015e570u, .f_prize = 0x00226f70u},
    {.game = 2, .name = "Budokai 2, PAL", .code = {{0x0024dca0u, 0x0024e9e4u, 0xf56c5411c4472fb1ull}, {0x00294510u, 0x00294654u, 0x42075b96a12ab8beull}, {0x00283480u, 0x002835e8u, 0xb80f7aa11b9f1b21ull}},
     .fighters = 0x006937f0u, .cups = 0x00693800u, .chapter = 0x00693a96u, .f_end = 0x00294510u, .mode = 0x0069426bu},
    {.game = 2, .name = "Dragon Ball Z 2, JAP", .code = {{0x0024ecb0u, 0x0024fb24u, 0x0be03ee8265cd7f0ull}, {0x00239000u, 0x002391ccu, 0x177a0a1580724524ull}, {0x002866e0u, 0x00286868u, 0xe1b70c4a0cace413ull}},
     .fighters = 0x006ab630u, .cups = 0x006ab640u, .chapter = 0x006ab8dau, .stories = 0x006ab84cu, .mode = 0x006ac0b8u},
    {.game = 3, .name = "Budokai 3, PAL", .code = {{0x002ff690u, 0x002ff934u, 0xaa0ede2a67796f1bull}, {0x002a4290u, 0x002a4380u, 0x04bcfd2096526d06ull}, {0x0026ffe0u, 0x00270188u, 0xf70749953e822652ull}},
     .fighters = 0x004b83f8u, .cups = 0x004b83e5u, .mode = 0x004b83e9u, .worlds = 0x004b8400u},
    {.game = 3, .name = "Dragon Ball Z 3, JAP", .code = {{0x0030b890u, 0x0030bb5cu, 0xa1a41f7b1dea6ef2ull}, {0x002adfd0u, 0x002ae0d0u, 0x3b45733e14aaa18aull}, {0x00277d80u, 0x00277f30u, 0x8c51563a00248d0aull}},
     .fighters = 0x0046e808u, .cups = 0x0046e7f5u, .mode = 0x0046e7f9u, .worlds = 0x0046e810u},
    {.game = 3, .name = "Budokai 3 Collector's Edition, PAL", .code = {{0x0030c500u, 0x0030c7ccu, 0xe9a424303f6fbf11ull}, {0x002ad3b0u, 0x002ad4b0u, 0xc3e692b7cba0709cull}, {0x00276860u, 0x00276a10u, 0x4283d20b8e2176b4ull}},
     .fighters = 0x0046f668u, .cups = 0x0046f655u, .mode = 0x0046f659u, .worlds = 0x0046f670u},
};

static const Follow* F;
static char path[1100];
static struct { int have; char when[24]; } got[MAX_TROPHIES];
static int dirty;
static uint32_t ticks;
static Ps2Fn orig_cmd, orig_prize;

static const uint8_t* mem(Ps2Ctx* c, uint32_t a) { return c->ram + (a & (PS2_RAM_SIZE - 1u)); }
static uint32_t rd32(Ps2Ctx* c, uint32_t a) { uint32_t v; memcpy(&v, mem(c, a & ~3u), 4); return v; }
static uint64_t rd64(Ps2Ctx* c, uint32_t a) { return rd32(c, a) | (uint64_t)rd32(c, a + 4) << 32; }
static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

static const char* const* list(int game, int* n) {
    *n = game == 1 ? (int)T1_COUNT : game == 2 ? (int)T2_COUNT : game == 3 ? (int)T3_COUNT : 0;
    return game == 1 ? ids1 : game == 2 ? ids2 : ids3;
}
const char* dbz_trophies_id(int game, int i) {
    int n;
    const char* const* l = list(game, &n);
    return i >= 0 && i < n ? l[i] : NULL;
}

/* ---- the file */
static void load(void) {
    memset(got, 0, sizeof got);
    FILE* f = path[0] ? fopen(path, "r") : NULL;
    if (!f) return;
    int n;
    const char* const* l = list(F->game, &n);
    char line[128], id[40], when[24];
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "%39s %23s", id, when) != 2) continue;
        for (int i = 0; i < n; ++i)
            if (!strcmp(l[i], id)) { got[i].have = 1; snprintf(got[i].when, sizeof got[i].when, "%s", when); }
    }
    fclose(f);
}
static void store(void) {
    dirty = 0; /* one attempt per trophy: a full disk does not slow the game */
    if (!path[0]) return;
    char tmp[1110];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
    int n;
    const char* const* l = list(F->game, &n);
    int ok = 1;
    for (int i = 0; i < n; ++i)
        if (got[i].have) ok &= fprintf(f, "%s %s\n", l[i], got[i].when) > 0;
    ok &= fclose(f) == 0;
#ifdef _WIN32
    if (ok) (void)remove(path); /* rename does not replace */
#endif
    if (!ok || rename(tmp, path) != 0) fprintf(stderr, "trophies: %s not written\n", path);
}
static void (*told)(const char* name, int grade);
void dbz_trophies_tell(void (*fn)(const char* name, int grade)) { told = fn; }
static void tell(const char* id) {
    for (size_t i = 0; told && i < sizeof trophy_names / sizeof trophy_names[0]; ++i)
        if (!strcmp(trophy_names[i].id, id)) told(trophy_names[i].name, trophy_names[i].grade);
}
static void give(int i) {
    if (got[i].have) return;
    got[i].have = 1;
    time_t t = time(NULL);
    const struct tm* tm = localtime(&t);
    if (!tm || !strftime(got[i].when, sizeof got[i].when, "%Y-%m-%dT%H:%M:%S", tm)) snprintf(got[i].when, sizeof got[i].when, "-");
    dirty = 1;
    fprintf(stderr, "trophies: %s\n", dbz_trophies_id(F->game, i));
    tell(dbz_trophies_id(F->game, i));
    int n, all = 1;
    (void)list(F->game, &n);
    for (int k = 0; k < n; ++k) all &= got[k].have;
    if (all) tell(F->game == 1 ? "b1_platinum" : F->game == 2 ? "b2_platinum" : "b3_platinum");
}
static void when(int i, int cond) { if (cond) give(i); }

/* ---- Budokai 1 */
static const struct { int8_t episode; uint8_t trophy; } b1_episodes[] = { /* flat index: 7 + 10 + 12 episodes */
    {0, T1_EP0}, {1, T1_EP1}, {2, T1_EP2}, {6, T1_EP6}, {7, T1_EP7}, {9, T1_EP9}, {13, T1_EP13},
    {16, T1_EP16}, {17, T1_EP17}, {19, T1_EP19}, {25, T1_EP25}, {28, T1_EP28}};

static void b1_command(Ps2Ctx* c) {
    /* command "go to": state 0x21 is what every ending of an episode asks for */
    const uint32_t args = rd32(c, (uint32_t)c->gpr[5][0] + 0x2cu);
    if (args && rd32(c, args + 4) == 0x21u) {
        const uint32_t ep = rd32(c, F->episode);
        for (size_t i = 0; i < sizeof b1_episodes / sizeof b1_episodes[0]; ++i)
            if (ep == (uint32_t)b1_episodes[i].episode) give(b1_episodes[i].trophy);
    }
    orig_cmd(c);
}
static void b1_prize(Ps2Ctx* c) {
    const uint32_t task = (uint32_t)c->gpr[4][0], before = rd32(c, task + 0x1cu);
    const int level = (int8_t)*mem(c, F->level);
    orig_prize(c);
    if (rd32(c, task + 0x1cu) != before && level >= 0 && level <= 2) give(T1_CUP1 + level); /* paid: next step */
}
static int slots(Ps2Ctx* c, const uint8_t* s, int n) {
    for (int i = 0; i < n; ++i)
        if (!*mem(c, F->fighters + s[i])) return 0;
    return 1;
}
static void b1_poll(Ps2Ctx* c) {
    /* a save started before the trophies: the episode that one opened proves it was finished */
    const uint32_t s = rd32(c, F->opened), n = rd32(c, F->opened + 4), y = rd32(c, F->opened + 8);
    when(T1_EP0, (s & (1u << 2 | 1u << 3)) != 0);
    when(T1_EP2, (s >> 6) & 1);
    when(T1_EP7, (n >> 2) & 1);
    when(T1_EP9, (n >> 5) & 1);
    when(T1_EP13, (n >> 7) & 1);
    when(T1_EP17, (y >> 2) & 1);
    when(T1_EP19, (y >> 3) & 1);
    when(T1_EP25, (y >> 9) & 1);
    static const uint8_t earth[] = {24, 5, 8, 21}, frieza[] = {13, 14}, cyborg[] = {16, 18, 19};
    when(T1_EARTH, slots(c, earth, 4));
    when(T1_FRIEZA, slots(c, frieza, 2));
    when(T1_CYBORG, slots(c, cyborg, 3));
    when(T1_SATAN, rd32(c, F->satan) != 0);
}

/* ---- Budokai 2 */
#define BIT(n) (UINT64_C(1) << (n))
static void b2_end(Ps2Ctx* c) {
    if (rd32(c, (uint32_t)c->gpr[4][0] + 0x40u) == 0 && (int8_t)*mem(c, F->chapter) > 0) give(T2_STORY_END);
    orig_cmd(c);
}
static void b2_poll(Ps2Ctx* c) {
    const int ch = (int8_t)*mem(c, F->chapter);
    if (ch >= 0 && ch <= 8) {
        when(T2_STORY1, ch >= 1);
        when(T2_STORY4, ch >= 4);
        when(T2_STORY8, ch == 8);
    }
    if (F->stories) when(T2_STORY_END, rd32(c, F->stories) & 0xffffu);
    uint64_t sum = 0;
    for (int i = 0; i < 3; ++i) {
        const uint32_t w = rd32(c, F->cups + 4u * (uint32_t)i);
        when(T2_CUP1 + i, w != 0);
        sum += w;
    }
    when(T2_CUP10, sum >= 10);
    const uint64_t m = rd64(c, F->fighters);
#define HAVE(x) (((x) & ~m) == 0)
    const uint64_t earth = BIT(8) | BIT(21) | BIT(24) | BIT(33), saiyan = BIT(3) | BIT(5), frieza = BIT(10) | BIT(11) | BIT(12) | BIT(15);
    const uint64_t cyborg = BIT(16) | BIT(17) | BIT(18) | BIT(20) | BIT(25), buu = BIT(29) | BIT(30) | BIT(31) | BIT(32) | BIT(35);
    when(T2_EARTH, HAVE(earth));
    when(T2_GOHAN, HAVE(BIT(2)));
    when(T2_SAIYAN, HAVE(saiyan));
    when(T2_FRIEZA, HAVE(frieza));
    when(T2_CYBORG, HAVE(cyborg));
    when(T2_BUU, HAVE(buu));
    when(T2_ALL, HAVE(earth | saiyan | frieza | cyborg | buu | BIT(2)));
    when(T2_MODE, *mem(c, F->mode) != 0);
}

/* ---- Budokai 3 */
static void b3_poll(Ps2Ctx* c) {
    static const uint8_t who[T3_BROLY + 1] = {0, 2, 3, 4, 7, 10, 11, 12, 13, 17, 34}; /* place in the character list */
    for (int i = T3_GOKU; i <= T3_BROLY; ++i) when(i, (rd64(c, F->worlds + (who[i] >> 5) * 8u) >> (who[i] % 32u * 2u)) & 3);
    for (int i = 0; i < 4; ++i) when(T3_CUP1 + i, *mem(c, F->cups + (uint32_t)i) != 0);
    const uint64_t m = rd64(c, F->fighters);
    when(T3_FAM_GOKU, HAVE(BIT(1) | BIT(3) | BIT(4) | BIT(5) | BIT(6)));
    when(T3_FAM_VEGETA, HAVE(BIT(7) | BIT(8) | BIT(9)));
    when(T3_EARTH, HAVE(BIT(14) | BIT(15) | BIT(17)));
    when(T3_FRIEZA, HAVE(BIT(20) | BIT(21) | BIT(27) | BIT(42)));
    when(T3_CYBORG, HAVE(BIT(28) | BIT(29) | BIT(30) | BIT(32) | BIT(33) | BIT(43)));
    when(T3_BUU, HAVE(BIT(34) | BIT(35) | BIT(36) | BIT(37) | BIT(16)));
    when(T3_FIERCE, HAVE(BIT(38) | BIT(39) | BIT(40) | BIT(41)));
    when(T3_ARENA, *mem(c, F->mode) != 0);
}

void dbz_trophies_vblank(Ps2Ctx* c) {
    if (!F) return;
    if (++ticks % 30u == 0) { /* twice a second: a few words of RAM */
        if (F->game == 1) b1_poll(c);
        else if (F->game == 2) b2_poll(c);
        else b3_poll(c);
    }
    if (dirty) store();
}

int dbz_trophies_install(Ps2Ctx* c, const char* dir) {
    static Ps2FuncEntry* table;
    F = NULL;
    ticks = 0;
    dirty = 0;
    path[0] = 0;
    for (size_t i = 0; i < sizeof follow / sizeof follow[0] && !F; ++i) {
        F = &follow[i];
        for (int k = 0; k < 3 && F && F->code[k].hi; ++k)
            if (fnv(c->ram + F->code[k].lo, F->code[k].hi - F->code[k].lo) != F->code[k].fnv) F = NULL;
    }
    if (!F) return 0;
    Ps2Override ov[2];
    Ps2Fn* to[2] = {&orig_cmd, &orig_prize};
    size_t n = 0;
    if (F->game == 1) {
        ov[n++] = (Ps2Override){F->f_result, b1_command};
        ov[n++] = (Ps2Override){F->f_prize, b1_prize};
    } else if (F->f_end) ov[n++] = (Ps2Override){F->f_end, b2_end};
    if (n) {
        Ps2Fn o[2] = {0};
        Ps2FuncEntry* t = ps2_override_table(c->funcs, c->func_count, ov, n, o);
        for (size_t i = 0; i < n; ++i)
            if (!t || !o[i]) { free(t); F = NULL; return 0; }
        for (size_t i = 0; i < n; ++i) *to[i] = o[i];
        free(table);
        table = t;
        c->funcs = t;
    }
    if (dir && dir[0] && (size_t)snprintf(path, sizeof path, "%s/trophies.txt", dir) >= sizeof path) path[0] = 0;
    load();
    fprintf(stderr, "trophies: %s followed (DEC-194)\n", F->name);
    return F->game;
}
