/*
 * HandItems - taiHEN plugin for Minecraft: PlayStation Vita Edition (PCSE00491)
 *
 * Draws the player's arm under held items, using the game's own first-person
 * arm code (the one it uses for the empty hand and the one-handed map).
 * The arm position can be adjusted live in-game and is saved to
 * ux0:data/handitems.txt. Build with -DNO_ADJUST (build.ps1 -NoAdjust) for v6.1,
 * which leaves out adjust mode and the button hooks and only reads the file.
 *
 * Built against the decrypted eboot of module "Minecraft_Client",
 * module NID 0x50974E2C (SHA-256 of eboot.bin.elf:
 * 5EACAAFB88FB1147F5593A5AD16E7C09CADF6140D371F4685BFD0C8074AFD63F).
 * On any other build the plugin does nothing.
 *
 * Addresses below are virtual addresses in that ELF (text segment linked at
 * 0x81000000, data segment at 0x81DA4000). They are rebased at runtime.
 */
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/ctrl.h>
#include <taihen.h>

/* ------------------------------------------------------------------ helpers */

static int bytes_equal(const void *a, const void *b, unsigned n) {
    const unsigned char *x = a, *y = b;
    for (unsigned i = 0; i < n; i++) if (x[i] != y[i]) return 0;
    return 1;
}
static void bytes_zero(void *p, unsigned n) {
    volatile unsigned char *x = p;
    for (unsigned i = 0; i < n; i++) x[i] = 0;
}
static int str_equal(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* ---------------------------------------------------------- game addresses */

#define EXPECTED_NID 0x50974E2Cu

#define TEXT_VA 0x81000000u
#define DATA_VA 0x81DA4000u

/* ItemInHandRenderer::renderArmWithItem(player, partialTicks, pitch, hand, swing, item, equip) */
#define VA_RENDER_ARM_WITH_ITEM 0x817B688Au
/* ItemInHandRenderer::renderPlayerArm(equip, swing, arm) */
#define VA_RENDER_PLAYER_ARM    0x817B5D24u
/* ItemInstance::isEmpty / ItemInstance::getItem */
#define VA_ITEM_IS_EMPTY        0x8120D494u
#define VA_ITEM_GET_ITEM        0x8120E51Eu
/* HumanoidArm::getOpposite */
#define VA_ARM_OPPOSITE         0x8124C5D0u
/* gl wrappers */
#define VA_GL_TRANSLATE         0x8177095Cu
#define VA_GL_ROTATE            0x81770970u
#define VA_GL_PUSH              0x817709A8u
#define VA_GL_POP               0x81770916u
#define VA_GL_SCALE             0x81770994u
/* Mth::sin (lookup table) / Mth::sqrt, the ones the item swing uses */
#define VA_MTH_SIN              0x812CCCC4u
#define VA_MTH_SQRT             0x812CCF62u
/* item renderer helpers: Tile::byItem, tile id, default state, "renders as 3D" */
#define VA_TILE_BY_ITEM         0x8105ED82u
#define VA_TILE_GET_ID          0x8105EC42u
#define VA_TILE_STATE           0x8105F49Eu
#define VA_CAN_RENDER_3D        0x816EF808u
/* ItemInstance::getUseAnimation */
#define VA_ITEM_USE_ANIM        0x81212A44u
#define USE_ANIM_EAT            1
#define USE_ANIM_DRINK          2
#define USE_ANIM_BLOCK          3
/* ItemInstance::getUseDuration, and the player's remaining use ticks field */
#define VA_ITEM_USE_DURATION    0x81212848u
#define PLAYER_USE_REMAINING    0x53C
#define USE_ANIM_BOW            4
#define USE_ANIM_TRIDENT        5
/* ticks for a full bow draw (20, or 10 in some modes) */
#define VA_BOW_CHARGE_TICKS     0x810A9960u
#define VA_ITEM_BOW             0x81DA599Cu /* Item* of the bow */

/* globals (data segment) */
#define VA_ARM_LEFT             0x81DC0640u /* HumanoidArm* LEFT  */
#define VA_ARM_RIGHT            0x81DC0644u /* HumanoidArm* RIGHT */
#define VA_ITEM_FILLED_MAP      0x81DA5B50u /* Item* filled map   */
#define VA_RENDER_DEVICE        0x81E693A0u /* renderer object    */
#define VA_ITEM_3D_A            0x81DA5C14u /* items the renderer always draws 3D */
#define VA_ITEM_3D_B            0x81DA5C9Cu
static const unsigned VA_SWORDS[5] = {      /* items with the sword block pose */
    0x81DA59C0u, 0x81DA59D0u, 0x81DA59BCu, 0x81DA59FCu, 0x81DA59E0u
};

/* Player virtual function offsets (bytes into vtable) */
#define VT_IS_INVISIBLE    0x238
#define VT_SPECIAL_POSE    0x22C
#define VT_GET_MAIN_ARM    0x5B8
#define VT_IS_USING_ITEM   0x5BC
#define VT_GET_USED_HAND   0x5C0
#define PLAYER_VIEW_MODE   0x950
/* renderer virtual function offset used for the hand offset */
#define VT_RENDER_QUERY    0x54
/* Item: nonzero = always drawn flat; block state: render shape */
#define VT_ITEM_FLAT_ONLY       0xAC
#define VT_STATE_RENDER_SHAPE   0x34

/* SceCtrl imports used by the game */
#define NID_LIB_SCECTRL               0xD197E3C7u
#define NID_CTRL_PEEK_BUFFER_POSITIVE 0xA9C3CED6u
#define NID_CTRL_PEEK_BUFFER_POSITIVE2 0x15F81E8Cu

/* First-bytes signatures (prologues, no relocated operands) */
static const unsigned char SIG_RENDER_ARM_WITH_ITEM[10] =
    {0x2d,0xe9,0xf0,0x4f,0x2d,0xed,0x08,0x8a,0x97,0xb0};
static const unsigned char SIG_RENDER_PLAYER_ARM[10] =
    {0x2d,0xe9,0xf0,0x4f,0x2d,0xed,0x08,0x8a,0x8b,0xb0};

typedef struct { void *ptr; void *ctrl; } SharedPtr;

typedef void  (*render_arm_with_item_t)(void *self, SharedPtr *player, int hand,
                                        SharedPtr *item, float partial, float pitch,
                                        float swing, float equip);
typedef void  (*render_player_arm_t)(void *self, void *arm, float equip, float swing);
typedef int   (*item_is_empty_t)(void *item);
typedef void *(*item_get_item_t)(void *item);
typedef void *(*arm_opposite_t)(void *arm);
typedef void  (*gl_translate_t)(float x, float y, float z);
typedef void  (*gl_rotate_t)(float deg, float x, float y, float z);
typedef void  (*gl_void_t)(void);
typedef int   (*void_int_t)(void);
typedef float (*mth_t)(float v);
typedef void *(*ptr_ptr_t)(void *p);
typedef int   (*ptr_int_t)(void *p);
typedef int   (*int_int_t)(int v);
typedef int   (*vfunc_int_t)(void *self);
typedef void *(*vfunc_ptr_t)(void *self);
typedef int   (*ctrl_peek_t)(int port, SceCtrlData *pad, int count);

static tai_hook_ref_t g_ref;
static SceUID g_hook = -1;
#ifndef NO_ADJUST
static tai_hook_ref_t g_ctrl_ref1, g_ctrl_ref2;
static SceUID g_ctrl_hook1 = -1, g_ctrl_hook2 = -1;
#endif

static render_player_arm_t fn_render_player_arm;
static item_is_empty_t     fn_item_is_empty;
static item_get_item_t     fn_item_get_item;
static arm_opposite_t      fn_arm_opposite;
static gl_translate_t      fn_translate;
static gl_rotate_t         fn_rotate;
static gl_void_t           fn_push;
static gl_void_t           fn_pop;
static gl_translate_t      fn_scale;
static void_int_t          fn_bow_charge_ticks;
static void **g_item_bow;
static mth_t               fn_sin;
static mth_t               fn_sqrt;
static ptr_ptr_t           fn_tile_by_item;
static ptr_int_t           fn_tile_get_id;
static ptr_ptr_t           fn_tile_state;
static int_int_t           fn_can_render_3d;
static ptr_int_t           fn_item_use_anim;
static ptr_int_t           fn_item_use_duration;
static void **g_item_3d_a, **g_item_3d_b, **g_swords[5];
static void **g_arm_left, **g_arm_right, **g_filled_map, **g_render;

/* ------------------------------------------------------------ arm position */
/*
 * Extra placement on top of the game's empty-hand arm pose, written for the
 * right arm (mirrored automatically for the left arm), one set per holding
 * style: tools/weapons, flat items, blocks.
 * Stored as integers: position in 1/1000 units, angles in 1/10 degrees.
 *   x: + right   y: + up   z: + toward the camera
 *   rx: tilt (pitch)   ry: turn (yaw)   rz: roll   (pivot: the fist)
 * All zero = exactly the game's own empty-hand arm.
 *
 * The fourth set is the arm that pulls the bow string: x y z place its fist
 * relative to the fist holding the bow (x mirrored, + = away from the screen
 * centre), and the angles turn it around its fist.
 */
enum { P_X, P_Y, P_Z, P_RX, P_RY, P_RZ, P_COUNT };
enum { CAT_TOOL, CAT_FLAT, CAT_BLOCK, CAT_PULL, CAT_COUNT };
#define CAT_STYLES 3   /* tools, flat, blocks */
static const int DEFAULT_POSE[CAT_COUNT][P_COUNT] = {
    {-124,  -65, 268, -216, 372, -657},   /* tools and weapons */
    {-123,  -38, 464, -230, 162, -577},   /* flat items */
    { -39, -134, 321,    0,   0,    0},   /* blocks */
    {-220,   60,  60,    0,   0,    0},   /* bow string arm */
};
static volatile int g_pose[CAT_COUNT][P_COUNT];
static volatile int g_main_cat = CAT_TOOL; /* pose set adjust mode edits */
static volatile int g_main_bow;            /* main hand holds a bow */

#define CONFIG_PATH "ux0:data/handitems.txt"

static int parse_ints(const char *s, int n, int *out, int count) {
    int got = 0, i = 0;
    while (got < count && i < n) {
        while (i < n && !(s[i] == '-' || (s[i] >= '0' && s[i] <= '9'))) i++;
        if (i >= n) break;
        int neg = 0, v = 0, digits = 0;
        if (s[i] == '-') { neg = 1; i++; }
        while (i < n && s[i] >= '0' && s[i] <= '9' && digits < 9) { v = v * 10 + (s[i] - '0'); i++; digits++; }
        if (!digits) continue;
        out[got++] = neg ? -v : v;
    }
    return got;
}

static int format_int(char *buf, int v) {
    char tmp[12]; int n = 0, len = 0;
    unsigned u = v < 0 ? (unsigned)(-v) : (unsigned)v;
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0) buf[len++] = '-';
    while (n) buf[len++] = tmp[--n];
    return len;
}

static int append_str(char *buf, int len, const char *s) {
    while (*s) buf[len++] = *s++;
    return len;
}

static int save_pose(void) {
    static const char *const names[CAT_COUNT] = {"tools", "flat", "blocks", "bow string arm"};
    char buf[512]; int len = 0;
    len = append_str(buf, len, "# HandItems arm positions: x y z tilt turn roll\n");
    for (int c = 0; c < CAT_COUNT; c++) {
        for (int i = 0; i < P_COUNT; i++) {
            len += format_int(buf + len, g_pose[c][i]);
            buf[len++] = ' ';
        }
        len = append_str(buf, len, "# ");
        len = append_str(buf, len, names[c]);
        buf[len++] = '\n';
    }
    SceUID fd = sceIoOpen(CONFIG_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0) return fd;
    sceIoWrite(fd, buf, len);
    sceIoClose(fd);
    return 0;
}

/* parse one line of numbers, ignoring anything after '#' */
static int parse_line(const char *s, int n, int *out) {
    int end = 0;
    while (end < n && s[end] != '#') end++;
    return parse_ints(s, end, out, P_COUNT);
}

static void load_pose(void) {
    for (int c = 0; c < CAT_COUNT; c++)
        for (int i = 0; i < P_COUNT; i++) g_pose[c][i] = DEFAULT_POSE[c][i];
    SceUID fd = sceIoOpen(CONFIG_PATH, SCE_O_RDONLY, 0);
    if (fd < 0) {
        save_pose(); /* first run: create the file with the defaults */
        return;
    }
    char buf[640];
    int n = sceIoRead(fd, buf, sizeof(buf));
    sceIoClose(fd);
    if (n <= 0) return;
    /* read lines that hold 6 numbers, in order: tools, flat, blocks, bow arm */
    int lines = 0, v[CAT_COUNT][P_COUNT];
    int pos = 0;
    while (pos < n && lines < CAT_COUNT) {
        int e = pos;
        while (e < n && buf[e] != '\n') e++;
        if (parse_line(buf + pos, e - pos, v[lines]) == P_COUNT)
            lines++;
        pos = e + 1;
    }
    if (lines >= CAT_STYLES) {
        for (int c = 0; c < lines; c++)
            for (int i = 0; i < P_COUNT; i++) g_pose[c][i] = v[c][i];
        if (lines < CAT_COUNT)
            save_pose();  /* v5 file: keep its positions, add the bow arm line */
    } else {
        /* file from an older version (different pivot): start fresh */
        save_pose();
    }
}
/* -------------------------------------------------------------- adjust mode */
/* Left out of the v6.1 build (NO_ADJUST): positions come only from the file. */
#ifndef NO_ADJUST
/*
 * Hold SELECT and press START to turn adjust mode on or off.
 * While it is on, the game does not see any buttons or sticks.
 *   D-pad          move the arm left/right/up/down
 *   L / R          move the arm away / closer   (also CIRCLE / CROSS)
 *   hold SQUARE +  D-pad left/right = turn, up/down = tilt,
 *                  L/R (or CIRCLE/CROSS) = roll
 *   TRIANGLE       back to default (for the style being held)
 * Changes apply to the holding style of the main-hand item.
 * Holding a bow, L and R still reach the game (so the bow can be drawn);
 * use CIRCLE / CROSS instead. While the bow is drawn, the string arm is edited.
 * Turning it off saves the positions to ux0:data/handitems.txt.
 */
static volatile int g_adjust;
static int g_prev_combo[8];
static SceInt64 g_last_time[8];
static SceInt64 g_move_acc[8], g_turn_acc[8];

#define MOVE_PER_SEC   250   /* 0.25 units per second */
#define TURN_PER_SEC   450   /* 45 degrees per second */
#define POS_LIMIT      2000
#define ANGLE_LIMIT    1800

static void nudge(int idx, int amount, int limit) {
    int c = g_main_cat;
    int v = g_pose[c][idx] + amount;
    if (v > limit) v = limit;
    if (v < -limit) v = -limit;
    g_pose[c][idx] = v;
}

static void process_pad(int port, SceCtrlData *pad, int count) {
    if (count <= 0 || !pad) return;
    unsigned slot = (unsigned)port & 7;
    SceCtrlData *last = &pad[count - 1];
    unsigned b = last->buttons;

    int combo = (b & SCE_CTRL_SELECT) && (b & SCE_CTRL_START);
    if (combo && !g_prev_combo[slot]) {
        g_adjust = !g_adjust;
        if (!g_adjust) save_pose();
        g_last_time[slot] = sceKernelGetProcessTimeWide();
    }
    g_prev_combo[slot] = combo;

    if (g_adjust) {
        SceInt64 now = sceKernelGetProcessTimeWide();
        SceInt64 dt_us = now - g_last_time[slot];
        g_last_time[slot] = now;
        if (dt_us < 0) dt_us = 0;
        if (dt_us > 100000) dt_us = 100000; /* ignore long gaps */
        /* carry leftover time so frequent polling still moves smoothly */
        g_move_acc[slot] += dt_us * MOVE_PER_SEC;
        g_turn_acc[slot] += dt_us * TURN_PER_SEC;
        int move = (int)(g_move_acc[slot] / 1000000);
        int turn = (int)(g_turn_acc[slot] / 1000000);
        g_move_acc[slot] -= (SceInt64)move * 1000000;
        g_turn_acc[slot] -= (SceInt64)turn * 1000000;
        unsigned l = SCE_CTRL_CIRCLE, r = SCE_CTRL_CROSS;
        if (!g_main_bow) {
            l |= SCE_CTRL_LTRIGGER | SCE_CTRL_L1;
            r |= SCE_CTRL_RTRIGGER | SCE_CTRL_R1;
        }

        if (b & SCE_CTRL_TRIANGLE) {
            for (int i = 0; i < P_COUNT; i++) g_pose[g_main_cat][i] = DEFAULT_POSE[g_main_cat][i];
        } else if (b & SCE_CTRL_SQUARE) {
            if (b & SCE_CTRL_LEFT)  nudge(P_RY,  turn, ANGLE_LIMIT);
            if (b & SCE_CTRL_RIGHT) nudge(P_RY, -turn, ANGLE_LIMIT);
            if (b & SCE_CTRL_UP)    nudge(P_RX,  turn, ANGLE_LIMIT);
            if (b & SCE_CTRL_DOWN)  nudge(P_RX, -turn, ANGLE_LIMIT);
            if (b & l)              nudge(P_RZ,  turn, ANGLE_LIMIT);
            if (b & r)              nudge(P_RZ, -turn, ANGLE_LIMIT);
        } else {
            if (b & SCE_CTRL_LEFT)  nudge(P_X, -move, POS_LIMIT);
            if (b & SCE_CTRL_RIGHT) nudge(P_X,  move, POS_LIMIT);
            if (b & SCE_CTRL_UP)    nudge(P_Y,  move, POS_LIMIT);
            if (b & SCE_CTRL_DOWN)  nudge(P_Y, -move, POS_LIMIT);
            if (b & l)              nudge(P_Z, -move, POS_LIMIT);
            if (b & r)              nudge(P_Z,  move, POS_LIMIT);
        }
    }

    /* Hide input from the game: everything while adjusting, and START while
       SELECT is held (so the combo never opens the pause menu). */
    for (int i = 0; i < count; i++) {
        if (g_adjust) {
            /* holding a bow: let L/R through so it can be drawn */
            unsigned keep = g_main_bow ? (SCE_CTRL_LTRIGGER | SCE_CTRL_RTRIGGER |
                                          SCE_CTRL_L1 | SCE_CTRL_R1) : 0u;
            pad[i].buttons &= keep;
            pad[i].lx = pad[i].ly = pad[i].rx = pad[i].ry = 128;
        } else if (pad[i].buttons & SCE_CTRL_SELECT) {
            pad[i].buttons &= ~(unsigned)SCE_CTRL_START;
        }
    }
}

static int call_ctrl(tai_hook_ref_t ref, int port, SceCtrlData *pad, int count) {
    struct _tai_hook_user *cur = (struct _tai_hook_user *)ref;
    struct _tai_hook_user *next = (struct _tai_hook_user *)cur->next;
    ctrl_peek_t orig = (ctrl_peek_t)(next ? next->func : cur->old);
    return orig(port, pad, count);
}

static int hook_ctrl_peek1(int port, SceCtrlData *pad, int count) {
    int ret = call_ctrl(g_ctrl_ref1, port, pad, count);
    process_pad(port, pad, ret);
    return ret;
}

static int hook_ctrl_peek2(int port, SceCtrlData *pad, int count) {
    int ret = call_ctrl(g_ctrl_ref2, port, pad, count);
    process_pad(port, pad, ret);
    return ret;
}

#endif /* NO_ADJUST */

/* ------------------------------------------------------------ arm drawing */

static inline void *vfunc(void *obj, unsigned off) {
    return *(void **)((char *)(*(void **)obj) + off);
}

static const float PI = 3.14159265f;

/* --- tiny 4x4 matrix math, column-major and post-multiplied like GL --- */
typedef struct { float m[16]; } Mat;

static void mat_identity(Mat *a) {
    for (int i = 0; i < 16; i++) a->m[i] = (i % 5 == 0) ? 1.0f : 0.0f;
}
static void mat_mul(Mat *a, const Mat *b) { /* a = a * b */
    Mat r;
    for (int col = 0; col < 4; col++)
        for (int row = 0; row < 4; row++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) s += a->m[k * 4 + row] * b->m[col * 4 + k];
            r.m[col * 4 + row] = s;
        }
    *a = r;
}
static void mat_point(const Mat *a, const float p[3], float out[3]) {
    for (int row = 0; row < 3; row++)
        out[row] = a->m[row] * p[0] + a->m[4 + row] * p[1] + a->m[8 + row] * p[2] + a->m[12 + row];
}
static float v_len(const float v[3]) { return fn_sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static float my_cos(float r) { return fn_sin(r + PI * 0.5f); }

/* Applies each step to a matrix, to the game's real GL stack, or both. */
typedef struct { Mat *m; int gl; } Xf;

static void xf_translate(Xf *x, float tx, float ty, float tz) {
    if (x->m) {
        Mat t; mat_identity(&t);
        t.m[12] = tx; t.m[13] = ty; t.m[14] = tz;
        mat_mul(x->m, &t);
    }
    if (x->gl) fn_translate(tx, ty, tz);
}
static void xf_rotate(Xf *x, float deg, float ax, float ay, float az) {
    if (deg == 0.0f) return;
    float len = fn_sqrt(ax * ax + ay * ay + az * az);
    if (len < 1e-6f) return;
    ax /= len; ay /= len; az /= len;
    if (x->m) {
        float r = deg * (PI / 180.0f), c = my_cos(r), s = fn_sin(r), t = 1.0f - c;
        Mat q; mat_identity(&q);
        q.m[0] = ax * ax * t + c;      q.m[4] = ax * ay * t - az * s; q.m[8]  = ax * az * t + ay * s;
        q.m[1] = ay * ax * t + az * s; q.m[5] = ay * ay * t + c;      q.m[9]  = ay * az * t - ax * s;
        q.m[2] = az * ax * t - ay * s; q.m[6] = az * ay * t + ax * s; q.m[10] = az * az * t + c;
        mat_mul(x->m, &q);
    }
    if (x->gl) fn_rotate(deg, ax, ay, az);
}

static float my_atan2(float y, float x) {
    float ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    if (ax < 1e-9f && ay < 1e-9f) return 0.0f;
    float z = ax > ay ? ay / ax : ax / ay, z2 = z * z;
    float r = z * (0.9998660f + z2 * (-0.3302995f + z2 * (0.1801410f + z2 * (-0.0851330f + z2 * 0.0208351f))));
    if (ay > ax) r = PI * 0.5f - r;
    if (x < 0) r = PI - r;
    return y < 0 ? -r : r;
}

/* The game's own first-person arm pose (renderPlayerArm with no swing/equip),
   up to where the arm model is drawn. Matrix only. */
static void arm_chain(Mat *m, float f) {
    Xf x = { m, 0 };
    xf_translate(&x, f * 0.64f, -0.6f, -0.72f);
    xf_rotate(&x, f * 45.0f, 0.0f, 1.0f, 0.0f);
    xf_translate(&x, -f, 3.6f, 3.5f);
    xf_rotate(&x, f * 120.0f, 0.0f, 0.0f, 1.0f);
    xf_rotate(&x, 200.0f, 1.0f, 0.0f, 0.0f);
    xf_rotate(&x, f * -135.0f, 0.0f, 1.0f, 0.0f);
    xf_translate(&x, f * 5.6f, 0.0f, 0.0f);
}

/* Shoulder joint and fist on the player arm model (1/16 units). */
static void arm_points(float f, float shoulder[3], float fist[3]) {
    shoulder[0] = f * -5.0f / 16.0f; shoulder[1] = 2.0f / 16.0f;  shoulder[2] = 0.0f;
    fist[0]     = f * -6.0f / 16.0f; fist[1]     = 12.0f / 16.0f; fist[2]     = 0.0f;
}

/* Resting arm placement: game per-hand offset, equip drop, the user's
   position, and the user's rotation around the fist (fist_c). */
static void rest_frame(Xf *x, float f, float ox, float oy, float equip,
                       const volatile int *pose, const float fist_c[3]) {
    xf_translate(x, ox, oy + equip * -0.6f, 0.0f);
    xf_translate(x, f * pose[P_X] * 0.001f, pose[P_Y] * 0.001f, pose[P_Z] * 0.001f);
    xf_translate(x, fist_c[0], fist_c[1], fist_c[2]);
    xf_rotate(x, f * pose[P_RZ] * 0.1f, 0.0f, 0.0f, 1.0f);
    xf_rotate(x, f * pose[P_RY] * 0.1f, 0.0f, 1.0f, 0.0f);
    xf_rotate(x, pose[P_RX] * 0.1f, 1.0f, 0.0f, 0.0f);
    xf_translate(x, -fist_c[0], -fist_c[1], -fist_c[2]);
}

/* How the item is being used, for the item frame. */
typedef struct {
    int   anim;      /* 0 = not using, else USE_ANIM_* */
    int   is_sword;  /* sword block pose */
    float eat_f;     /* eating: remaining ticks - partial + 1 */
    float eat_t;     /* eating: eat_f / use duration */
    float charge;    /* bow / trident: ticks spent drawing */
    float pull;      /* bow / trident: how far drawn, 0..1 */
} Use;

/* The game's held-item frame, copied from renderArmWithItem. */
static void item_frame(Mat *m, float f, float ox, float oy, float swing, float equip,
                       const Use *use) {
    Xf x = { m, 0 };
    if (use->anim == USE_ANIM_EAT || use->anim == USE_ANIM_DRINK) {
        /* bob while eating, then the item moving up to the mouth */
        float bob = my_cos(use->eat_f / 4.0f * PI) * 0.1f;
        if (bob < 0.0f) bob = -bob;
        xf_translate(&x, 0.0f, use->eat_t < 0.8f ? bob : 0.0f, 0.0f);
        float t = use->eat_t, t2 = t * t, t4 = t2 * t2, t8 = t4 * t4, t16 = t8 * t8;
        float k = 1.0f - t16 * t8 * t2 * t;  /* 1 - t^27 */
        xf_translate(&x, f * k * 0.6f, k * -0.5f, 0.0f);
        xf_rotate(&x, f * k * 90.0f, 0.0f, 1.0f, 0.0f);
        xf_rotate(&x, k * 10.0f, 1.0f, 0.0f, 0.0f);
        xf_rotate(&x, f * k * 30.0f, 0.0f, 0.0f, 1.0f);
        xf_translate(&x, f * 0.56f, -0.52f + equip * -0.6f, -0.72f);
        return;
    }
    if (use->anim == USE_ANIM_BLOCK) {
        xf_translate(&x, f * 0.56f, -0.52f + equip * -0.6f, -0.72f);
        if (use->is_sword) {
            xf_translate(&x, f * -0.2f, 0.08f, 0.0f);
            xf_rotate(&x, -80.0f, 1.0f, 0.0f, 0.0f);
            xf_rotate(&x, f * 10.0f, 0.0f, 1.0f, 0.0f);
            xf_rotate(&x, f * 60.0f, 0.0f, 0.0f, 1.0f);
        }
        return;
    }
    if (use->anim == USE_ANIM_BOW) {
        /* drawing a bow (the scale step only stretches the bow, skipped) */
        xf_translate(&x, ox, oy, 0.0f);
        xf_translate(&x, f * 0.56f, -0.52f + equip * -0.6f, -0.72f);
        xf_translate(&x, f * -0.2785682f, 0.18344387f, 0.15731531f);
        xf_rotate(&x, -13.935f, 1.0f, 0.0f, 0.0f);
        xf_rotate(&x, f * 35.3f, 0.0f, 1.0f, 0.0f);
        xf_rotate(&x, f * -9.785f, 0.0f, 0.0f, 1.0f);
        if (use->pull > 0.1f)
            xf_translate(&x, 0.0f, fn_sin((use->charge - 0.1f) * 1.3f) * (use->pull - 0.1f) * 0.004f, 0.0f);
        xf_translate(&x, 0.0f, 0.0f, use->pull * 0.04f);
        xf_rotate(&x, f * 45.0f, 0.0f, -1.0f, 0.0f);
        return;
    }
    if (use->anim == USE_ANIM_TRIDENT) {
        xf_translate(&x, f * 0.56f, -0.52f + equip * -0.6f, -0.72f);
        xf_translate(&x, 0.0f, 0.85f, 0.0f);
        xf_translate(&x, 0.0f, 0.0f, -0.2f + use->pull * 0.3f);
        xf_rotate(&x, -60.0f, 1.0f, 0.0f, 0.0f);
        xf_rotate(&x, -10.0f, 0.0f, 1.0f, 0.0f);
        if (use->pull > 0.1f)
            xf_translate(&x, 0.0f, fn_sin((use->charge - 0.1f) * 1.3f) * 0.01f * (use->pull - 0.1f), 0.0f);
        return;
    }
    if (swing == 0.0f)
        xf_translate(&x, ox, oy, 0.0f);
    float sq = fn_sqrt(swing);
    xf_translate(&x, f * -0.4f * fn_sin(sq * PI), 0.2f * fn_sin(sq * 2.0f * PI), -0.2f * fn_sin(swing * PI));
    xf_translate(&x, f * 0.56f, -0.52f + equip * -0.6f, -0.72f);
    xf_rotate(&x, f * (45.0f + fn_sin(swing * swing * PI) * -20.0f), 0.0f, 1.0f, 0.0f);
    float s = fn_sin(sq * PI);
    xf_rotate(&x, f * s * -20.0f, 0.0f, 0.0f, 1.0f);
    xf_rotate(&x, s * -80.0f, 1.0f, 0.0f, 0.0f);
    xf_rotate(&x, f * -45.0f, 0.0f, 1.0f, 0.0f);
}

/* Same per-hand offset the game applies before the empty hand. */
static void hand_offset(void *player, void *arm, float *ox, float *oy) {
    *ox = 0.0f; *oy = 0.0f;
    int mode = *(int *)((char *)player + PLAYER_VIEW_MODE);
    if (mode == 1 || mode == 2) {
        *oy = 0.08f;
    } else {
        int shift = (mode == 3 || mode == 4);
        if (!shift) {
            void *rd = *g_render;
            shift = rd ? !((vfunc_int_t)vfunc(rd, VT_RENDER_QUERY))(rd) : 0;
        }
        if (shift)
            *ox = (arm == *g_arm_left) ? 0.3f : -0.3f;
    }
}

/* The arm at rest: its shoulder S, fist H0, and the fist pivot fist_c. */
typedef struct {
    void *arm;
    float f, ox, oy, equip;
    const volatile int *pose;
    float fist_c[3], S[3], H0[3];
} ArmRest;

static void arm_rest(ArmRest *a, void *player, void *arm, float equip, const volatile int *pose) {
    a->arm = arm;
    a->f = (arm == *g_arm_right) ? 1.0f : -1.0f;
    hand_offset(player, arm, &a->ox, &a->oy);
    a->equip = equip;
    a->pose = pose;
    float shoulder_l[3], fist_l[3];
    arm_points(a->f, shoulder_l, fist_l);
    Mat chain; mat_identity(&chain); arm_chain(&chain, a->f);
    mat_point(&chain, fist_l, a->fist_c);
    Mat full; mat_identity(&full);
    { Xf x = { &full, 0 }; rest_frame(&x, a->f, a->ox, a->oy, equip, pose, a->fist_c); }
    mat_mul(&full, &chain);
    mat_point(&full, shoulder_l, a->S);
    mat_point(&full, fist_l, a->H0);
}

/* Is a point outside the visible screen (or behind the camera)? */
static int off_screen(const float p[3]) {
    if (p[2] > -0.05f) return 1;
    float sx = p[0] / -p[2], sy = p[1] / -p[2];
    return sy < -0.78f || sx > 1.30f || sx < -1.30f;
}

/* Draw the arm with its fist moved to H. The shoulder stays where it is and
   the arm turns to point at H. To reach further the arm first slides along
   its length, but only as far as its shoulder end stays out of view; any
   remaining reach is made up by lengthening the arm a little. */
static void render_arm_at(void *self, const ArmRest *a, const float H[3]) {
    const float *S = a->S, *H0 = a->H0;
    float d0[3] = { H0[0] - S[0], H0[1] - S[1], H0[2] - S[2] };
    float d[3]  = { H[0] - S[0],  H[1] - S[1],  H[2] - S[2] };
    float axis[3] = { d0[1] * d[2] - d0[2] * d[1], d0[2] * d[0] - d0[0] * d[2], d0[0] * d[1] - d0[1] * d[0] };
    float l0 = v_len(d0), l1 = v_len(d), la = v_len(axis);
    float dot = d0[0] * d[0] + d0[1] * d[1] + d0[2] * d[2];
    float angle = my_atan2(la, dot) * (180.0f / PI);
    float ext = l1 - l0;
    float u[3] = {0.0f, 1.0f, 0.0f};
    if (l1 > 1e-6f) { u[0] = d[0] / l1; u[1] = d[1] / l1; u[2] = d[2] / l1; }

    /* slide as far as the shoulder end (2/16 past the joint) stays hidden */
    float slide = ext;
    if (ext > 0.0f) {
        float e[3];
        for (int i = 0; i < 3; i++) e[i] = S[i] + u[i] * (ext - 0.125f);
        if (!off_screen(e)) {
            float lo = 0.0f, hi = ext;
            for (int it = 0; it < 14; it++) {
                float mid = 0.5f * (lo + hi);
                for (int i = 0; i < 3; i++) e[i] = S[i] + u[i] * (mid - 0.125f);
                if (off_screen(e)) lo = mid; else hi = mid;
            }
            slide = lo;
        }
    }
    float stretch = (l0 > 1e-6f) ? (l0 + ext - slide) / l0 : 1.0f;
    if (stretch > 1.6f) stretch = 1.6f;

    fn_push();
    Xf gl = { 0, 1 };
    xf_translate(&gl, S[0] + u[0] * slide, S[1] + u[1] * slide, S[2] + u[2] * slide);
    if (stretch > 1.001f) {
        /* lengthen along u: turn u onto Y, scale Y, turn back */
        float qa[3] = { -u[2], 0.0f, u[0] };   /* u x Y */
        float ql = v_len(qa);
        float qang = my_atan2(ql, u[1]) * (180.0f / PI);
        if (ql < 1e-6f) { qa[0] = 1.0f; qa[1] = 0.0f; qa[2] = 0.0f; }
        xf_rotate(&gl, -qang, qa[0], qa[1], qa[2]);
        fn_scale(1.0f, stretch, 1.0f);
        xf_rotate(&gl, qang, qa[0], qa[1], qa[2]);
    }
    if (la > 1e-6f && angle > 0.01f)
        xf_rotate(&gl, angle, axis[0], axis[1], axis[2]);
    xf_translate(&gl, -S[0], -S[1], -S[2]);
    rest_frame(&gl, a->f, a->ox, a->oy, a->equip, a->pose, a->fist_c);
    fn_render_player_arm(self, a->arm, 0.0f, 0.0f);
    fn_pop();
}

/* Draws the arm holding the item; returns where its fist went in fist_out. */
static void draw_arm(void *self, void *player, int hand, float swing, float equip,
                     int cat, const Use *use, float fist_out[3]) {
    void *arm = ((vfunc_ptr_t)vfunc(player, VT_GET_MAIN_ARM))(player);
    if (hand != 0)
        arm = fn_arm_opposite(arm);
    ArmRest a;
    arm_rest(&a, player, arm, equip, g_pose[cat]);
    float f = a.f;

    /* where the item carries the fist now: the fist keeps its place relative
       to the item's resting spot and follows the item's motion */
    float item_rest[3] = { a.ox + f * 0.56f, a.oy - 0.52f + equip * -0.6f, -0.72f };
    float rel[3] = { a.H0[0] - item_rest[0], a.H0[1] - item_rest[1], a.H0[2] - item_rest[2] };
    Mat it; mat_identity(&it);
    item_frame(&it, f, a.ox, a.oy, swing, equip, use);
    float H[3]; mat_point(&it, rel, H);
    render_arm_at(self, &a, H);
    if (fist_out) { fist_out[0] = H[0]; fist_out[1] = H[1]; fist_out[2] = H[2]; }
}

/* The other arm pulling the bow string, its fist placed relative to the
   fist holding the bow and drawn back toward the camera as the bow pulls. */
static void draw_string_arm(void *self, void *player, void *bow_arm, float equip,
                            const Use *use, const float bow_fist[3]) {
    void *arm = fn_arm_opposite(bow_arm);
    const volatile int *p = g_pose[CAT_PULL];
    /* x y z are the offset from the bow fist, so the rest pose only turns */
    int turn_only[P_COUNT] = { 0, 0, 0, p[P_RX], p[P_RY], p[P_RZ] };
    ArmRest a;
    arm_rest(&a, player, arm, equip, turn_only);
    float fb = (bow_arm == *g_arm_right) ? 1.0f : -1.0f;
    float pull = use->pull > 1.0f ? 1.0f : use->pull;
    float H[3] = {
        bow_fist[0] + fb * p[P_X] * 0.001f,
        bow_fist[1] + p[P_Y] * 0.001f + pull * 0.04f,
        bow_fist[2] + p[P_Z] * 0.001f + pull * 0.08f,
    };
    render_arm_at(self, &a, H);
}
/* --- which holding style the game uses for an item --- */
static int class_is_tool(void *item) {
    static const char *const tools[] = {
        "9SwordItem", "11PickaxeItem", "10ShovelItem", "7AxeItem", "7HoeItem",
        "10DiggerItem", "14FishingRodItem", "18CarrotOnAStickItem",
    };
    void **vt = *(void ***)item;
    if (!vt) return 0;
    void **ti = (void **)vt[-1];
    if (!ti) return 0;
    const char *name = (const char *)ti[1];
    if (!name) return 0;
    for (unsigned i = 0; i < sizeof(tools) / sizeof(tools[0]); i++)
        if (str_equal(name, tools[i])) return 1;
    return 0;
}

static int item_category(void *item) {
    /* 3D blocks: same test as the game's item renderer */
    void *tile = fn_tile_by_item(item);
    int id = tile ? fn_tile_get_id(tile) : -1;
    if (item == *g_item_3d_a || item == *g_item_3d_b || id == 0x100 || (id >= 0xDB && id <= 0xEA))
        return CAT_BLOCK;
    if (tile && !((vfunc_int_t)vfunc(item, VT_ITEM_FLAT_ONLY))(item)) {
        void *state = fn_tile_state(tile);
        if (state && fn_can_render_3d(((vfunc_int_t)vfunc(state, VT_STATE_RENDER_SHAPE))(state)))
            return CAT_BLOCK;
    }
    return class_is_tool(item) ? CAT_TOOL : CAT_FLAT;
}

static int item_is_sword(void *item) {
    for (int i = 0; i < 5; i++)
        if (item == *g_swords[i]) return 1;
    return 0;
}

static void hook_render_arm_with_item(void *self, SharedPtr *player, int hand,
                                      SharedPtr *item, float partial, float pitch,
                                      float swing, float equip) {
    if (self && player && player->ptr && item && item->ptr) {
        void *p  = player->ptr;
        void *it = item->ptr;
        if (!fn_item_is_empty(it)) {
            void *itm = fn_item_get_item(it);
            int cat = item_category(itm);

            int using_it = ((vfunc_int_t)vfunc(p, VT_IS_USING_ITEM))(p)
                        && ((vfunc_int_t)vfunc(p, VT_GET_USED_HAND))(p) == hand;
            Use use = { 0, 0, 0.0f, 0.0f, 0.0f, 0.0f };
            int shown = 1;
            if (using_it) {
                use.anim = fn_item_use_anim(it);
                int duration = fn_item_use_duration(it);
                int remaining = *(int *)((char *)p + PLAYER_USE_REMAINING);
                float used = (float)duration - ((float)remaining - partial + 1.0f);
                if (use.anim == USE_ANIM_BLOCK) {
                    use.is_sword = item_is_sword(itm);
                } else if (use.anim == USE_ANIM_EAT || use.anim == USE_ANIM_DRINK) {
                    if (duration > 0) {
                        use.eat_f = (float)remaining - partial + 1.0f;
                        use.eat_t = use.eat_f / (float)duration;
                    } else {
                        shown = 0;
                    }
                } else if (use.anim == USE_ANIM_BOW) {
                    int ticks = fn_bow_charge_ticks();
                    float t = ticks > 0 ? used / (float)ticks : 1.0f;
                    float pull = (t * t + t * 2.0f) / 3.0f;
                    use.charge = used;
                    use.pull = pull > 1.0f ? 1.0f : pull;
                } else if (use.anim == USE_ANIM_TRIDENT) {
                    float pull = used / 10.0f;
                    use.charge = used;
                    use.pull = pull < 0.0f ? 0.0f : (pull > 1.0f ? 1.0f : pull);
                } else {
                    shown = 0;
                }
            }
            int drawing_bow = using_it && use.anim == USE_ANIM_BOW;
            if (hand == 0) {
                g_main_bow = (itm == *g_item_bow);
                g_main_cat = drawing_bow ? CAT_PULL : cat;
            }

            if (shown
                && itm != *g_filled_map                               /* map already has hands */
                && !((vfunc_int_t)vfunc(p, VT_IS_INVISIBLE))(p)       /* invisible: no arm */
                && !((vfunc_int_t)vfunc(p, VT_SPECIAL_POSE))(p)) {    /* special item pose */
                float fist[3];
                draw_arm(self, p, hand, swing, equip, cat, &use, fist);
                /* the game hides the other hand while a bow is drawn, so
                   draw the string-pulling arm here */
                if (drawing_bow) {
                    void *bow_arm = ((vfunc_ptr_t)vfunc(p, VT_GET_MAIN_ARM))(p);
                    if (hand != 0) bow_arm = fn_arm_opposite(bow_arm);
                    draw_string_arm(self, p, bow_arm, equip, &use, fist);
                }
            }
        }
    }
    /* Same as TAI_CONTINUE, but through a fully typed pointer: the stock macro
       calls without a prototype, which would promote the floats to doubles. */
    struct _tai_hook_user *cur = (struct _tai_hook_user *)g_ref;
    struct _tai_hook_user *next = (struct _tai_hook_user *)cur->next;
    render_arm_with_item_t orig = (render_arm_with_item_t)(next ? next->func : cur->old);
    orig(self, player, hand, item, partial, pitch, swing, equip);
}
/* ------------------------------------------------------------ module entry */

int _start(SceSize argc, const void *args) __attribute__((weak, alias("module_start")));
int module_start(SceSize argc, const void *args) {
    (void)argc; (void)args;
    tai_module_info_t tinfo;
    bytes_zero(&tinfo, sizeof(tinfo));
    tinfo.size = sizeof(tinfo);
    if (taiGetModuleInfo(TAI_MAIN_MODULE, &tinfo) < 0)
        return SCE_KERNEL_START_SUCCESS;
    if (tinfo.module_nid != EXPECTED_NID || !str_equal(tinfo.name, "Minecraft_Client"))
        return SCE_KERNEL_START_SUCCESS; /* different game or version: do nothing */

    SceKernelModuleInfo minfo;
    bytes_zero(&minfo, sizeof(minfo));
    minfo.size = sizeof(minfo);
    if (sceKernelGetModuleInfo(tinfo.modid, &minfo) < 0)
        return SCE_KERNEL_START_SUCCESS;

    unsigned text = (unsigned)minfo.segments[0].vaddr;
    unsigned dat  = (unsigned)minfo.segments[1].vaddr;
    if (!text || !dat)
        return SCE_KERNEL_START_SUCCESS;

#define T(va) (text + ((va) - TEXT_VA))
#define TF(va) (T(va) | 1u)
#define D(va) ((void **)(dat + ((va) - DATA_VA)))

    if (!bytes_equal((void *)T(VA_RENDER_ARM_WITH_ITEM), SIG_RENDER_ARM_WITH_ITEM, sizeof(SIG_RENDER_ARM_WITH_ITEM))
     || !bytes_equal((void *)T(VA_RENDER_PLAYER_ARM), SIG_RENDER_PLAYER_ARM, sizeof(SIG_RENDER_PLAYER_ARM)))
        return SCE_KERNEL_START_SUCCESS;

    fn_render_player_arm = (render_player_arm_t)TF(VA_RENDER_PLAYER_ARM);
    fn_item_is_empty     = (item_is_empty_t)TF(VA_ITEM_IS_EMPTY);
    fn_item_get_item     = (item_get_item_t)TF(VA_ITEM_GET_ITEM);
    fn_arm_opposite      = (arm_opposite_t)TF(VA_ARM_OPPOSITE);
    fn_translate         = (gl_translate_t)TF(VA_GL_TRANSLATE);
    fn_rotate            = (gl_rotate_t)TF(VA_GL_ROTATE);
    fn_push              = (gl_void_t)TF(VA_GL_PUSH);
    fn_pop               = (gl_void_t)TF(VA_GL_POP);
    fn_scale             = (gl_translate_t)TF(VA_GL_SCALE);
    fn_bow_charge_ticks  = (void_int_t)TF(VA_BOW_CHARGE_TICKS);
    g_item_bow           = D(VA_ITEM_BOW);
    fn_sin               = (mth_t)TF(VA_MTH_SIN);
    fn_sqrt              = (mth_t)TF(VA_MTH_SQRT);
    fn_tile_by_item      = (ptr_ptr_t)TF(VA_TILE_BY_ITEM);
    fn_tile_get_id       = (ptr_int_t)TF(VA_TILE_GET_ID);
    fn_tile_state        = (ptr_ptr_t)TF(VA_TILE_STATE);
    fn_can_render_3d     = (int_int_t)TF(VA_CAN_RENDER_3D);
    fn_item_use_anim     = (ptr_int_t)TF(VA_ITEM_USE_ANIM);
    fn_item_use_duration = (ptr_int_t)TF(VA_ITEM_USE_DURATION);
    g_item_3d_a  = D(VA_ITEM_3D_A);
    g_item_3d_b  = D(VA_ITEM_3D_B);
    for (int i = 0; i < 5; i++) g_swords[i] = D(VA_SWORDS[i]);
    g_arm_left   = D(VA_ARM_LEFT);
    g_arm_right  = D(VA_ARM_RIGHT);
    g_filled_map = D(VA_ITEM_FILLED_MAP);
    g_render     = D(VA_RENDER_DEVICE);

    load_pose();

    g_hook = taiHookFunctionOffset(&g_ref, tinfo.modid, 0,
                                   VA_RENDER_ARM_WITH_ITEM - TEXT_VA, 1,
                                   hook_render_arm_with_item);
#ifndef NO_ADJUST
    if (g_hook >= 0) {
        g_ctrl_hook1 = taiHookFunctionImport(&g_ctrl_ref1, TAI_MAIN_MODULE, NID_LIB_SCECTRL,
                                             NID_CTRL_PEEK_BUFFER_POSITIVE, hook_ctrl_peek1);
        g_ctrl_hook2 = taiHookFunctionImport(&g_ctrl_ref2, TAI_MAIN_MODULE, NID_LIB_SCECTRL,
                                             NID_CTRL_PEEK_BUFFER_POSITIVE2, hook_ctrl_peek2);
    }
#endif
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize argc, const void *args) {
    (void)argc; (void)args;
#ifndef NO_ADJUST
    if (g_ctrl_hook2 >= 0) taiHookRelease(g_ctrl_hook2, g_ctrl_ref2);
    if (g_ctrl_hook1 >= 0) taiHookRelease(g_ctrl_hook1, g_ctrl_ref1);
#endif
    if (g_hook >= 0) taiHookRelease(g_hook, g_ref);
    return SCE_KERNEL_STOP_SUCCESS;
}
