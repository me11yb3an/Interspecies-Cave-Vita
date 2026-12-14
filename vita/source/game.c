#include "game.h"
#include "pack.h"
#include "gfx.h"
#include "audio.h"
#include "hud_tatie_frames.h"
#include "oped_text_data.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/rtc.h>

#ifndef M_PI
#define M_PI 3.14159265358979f
#endif

/* GamePhase sizes the gameplay camera at 2.7 orthographic (a 5.4-unit-tall
 * view), not the 3.225 serialized on Main Camera.  The authored StageBackImg
 * is exactly 12.8x5.4 and fills that view; at Vita's 540 px the PC scale is
 * 100 px per world unit.  The capture camera zooms 2.7 -> 1.35. */
#define PPU_BASE  100.0f
static float g_ppu = PPU_BASE;
#define PPU       g_ppu
#define VIEW_W    960.0f
#define VIEW_H    540.0f
#define GRAVITY   29.43f   /* Unity Physics2D -9.81 x player gravityScale 3 */
#define MAX_FALL  13.0f
#define RUN_SPEED 4.0f
#define JUMP_VEL  6.0f
#define PL_HW     0.13f   /* Player BodyCollider polygon: x -0.13..+0.13 */
/* PC Player/GroundCol is 0.010 wide at x=0 (level5: x -20.215..-20.205).
 * The full body width must not be used for support: on a slope it picks the
 * uphill edge and lifts the feet off the downhill side. */
#define PL_FOOT_HW 0.005f
#define PL_HH     0.42f   /* feet anchor used by movement and sprite draw */
/* PlayerView.MoveColliderCng (State_Pl_Move.OnEnter) raises the body
 * polygon's bottom corners from y=0.2 to y=0.1.  The centre point stays at
 * the feet.  The port's movement body is an AABB, so use the raised bottom
 * while running; otherwise every 2-6 cm walkway lip becomes a wall. */
#define PL_RUN_BODY_BOTTOM 0.1f
/* PC Player/BodyCollider is a hexagon: the centre bottom is at the feet and
 * both side corners are 0.20 above it.  A flat AABB catches the uphill corner
 * on a ramp, so a sliding body uses the authored corner height. */
#define PL_SLIDE_BODY_BOTTOM 0.20f
/* Fake Udonge's authored H pair canvas: 242x152 at 100 PPU. */
#define FAKE_H_W 2.42f
#define FAKE_H_H 1.52f
/* Stage3BossGimmick prefab localScale is (0.75, 0.75, 0.75). */
#define FAKE_BOSS_SCALE 0.75f
/* Boss 3's two PlayerSeach_Hit children are offset from the pop-point
 * transforms.  Stage 3's fifteen children all serialize offset (0,0). */
#define BOSS3_POP_A_X 0.1f
#define BOSS3_POP_A_TRIGGER_DX (-4.03f)
#define BOSS3_POP_B_X (-7.99f)
#define BOSS3_POP_B_TRIGGER_DX 4.0f
/* Stage3_UdongePopPoint plays one burst per point; two points can spawn in
 * the same frame, so keep a small ring instead of one global slot. */
#define POP_EFFECT_SLOTS 4
/* PC SavePoint SpriteRenderer: 115 px high, pivot 0.5, 100 PPU. */
#define SAVE_FLAG_HALF_H 0.575f
/* PC LevarGachaView hierarchy (stage2_ui.jsonl): the root is positioned at
 * the player/enemy screen point, KeyImage is a 121x66 child at (0,0), and
 * EscapeGageWaku is an 180x28 child at (0,-53.6).  EscapeGageBar is 174x8 at
 * (-85.98,-8.05) under the base with pivot x=0, scaled on X. */
#define LEVER_GACHA_BASE_DY 53.6f
#define LEVER_GACHA_BAR_DY 8.05f
#define LEVER_GACHA_BAR_X (-85.98f)
#define LEVER_GACHA_BASE_W 180.0f
#define LEVER_GACHA_HALF_W (LEVER_GACHA_BASE_W * 0.5f)
/* TatieImage's 513-wide rect starts at -120.8 and its visible art ends near
 * x=392.  Escape gauges must not be drawn under that closeup. */
#define HUD_TATIE_GAUGE_CLEAR_X 400.0f
/* Owner-requested nudge from the PC root height for the Vita composition. */
#define ESCAPE_GAUGE_DROP 12.0f
/* AnimePlayer.Saimin maps to udonge_H_saimin: 8 frames at 10 fps. */
#define SAIMIN_CLIP_LEN 0.8f
/* GameUIView anchored (-31,0) at anchor x=.532 of the 960-wide canvas puts
 * its centre at x=479.72; LeverGachaUI anchored (-188.6,35) is the authored
 * prefab default used by the saimin branch, in canvas coords (291.12,235). */
#define LEVER_GACHA_DEFAULT_X 291.12f
#define LEVER_GACHA_DEFAULT_Y 235.0f
/* User-confirmed PC composition offset for the worm nest and the floor
 * tentacle beds: their authored base sits two source pixels below the
 * walkway the player stands on. */
#define FLOOR_PROP_SINK (2.0f / PPU_BASE)
/* Enemy5's packed origin is its sprite centre, 0.22 above the prefab root.
 * EnemyPopPoint is root+(0.115,0.884), so relative to the packed origin it is
 * +(0.115,0.664); PlayerSeach_Hit's centre is root+1.1220433, i.e. +0.9020433. */
#define E5_POP_X_OFFSET 0.115f
#define E5_POP_Y_OFFSET 0.664f
#define E5_SEARCH_X_OFFSET 0.0f
#define E5_SEARCH_Y_OFFSET 0.9020433f
#define E5_SEARCH_HW 4.2f
#define E5_SEARCH_HH 1.93f
/* Enemy7's authored prefab root is 1.699 below the packed sprite centre. */
#define E7_ROOT_Y_OFFSET (-1.699f)
#define E7_CORE_DX 0.098f
#define E7_CORE_DY (-0.853f)
#define E7_CORE_STEP 1.134f
#define E7_CORE_HP 120  /* owner request: double the authored 60 HP core */
#define ENEMY_WALK_GROUND_PROBE 0.08f  /* keep horizontal probes off the floor cell */
/* Boss3View serialized bossMoveXLeft/Right/YTop/YBtm are children of the
 * boss root.  State_Boss3_Float reads their world positions after the 1 s
 * fly-in to BossInPostion (-2.31,-0.49), so add that root offset. */
#define BOSS3_MOVE_XL   (-9.98f)
#define BOSS3_MOVE_XR   (-2.62f)
#define BOSS3_MOVE_YT    0.01f
#define BOSS3_MOVE_YB   (-1.82f)
/* Boss3View.RedFlashObject PolygonCollider2D, 20-point convex hull in the
 * boss root's local space.  The child sits at (0,0); localScale.x = -1
 * mirrors it when the boss turns. */
static const float BOSS3_FLASH_POLY[20][2] = {
    { -5.195000f, -3.965000f },
    { -5.015000f, -4.155000f },
    { -4.905000f, -4.265000f },
    { -4.845000f, -4.265000f },
    { -4.685000f, -4.195000f },
    { -4.445000f, -4.085000f },
    {  4.705000f,  0.115000f },
    {  4.965000f,  0.235000f },
    {  5.115000f,  0.305000f },
    {  5.125000f,  0.345000f },
    {  5.195000f,  0.665000f },
    {  5.195000f,  0.755000f },
    {  5.155000f,  0.805000f },
    {  4.915000f,  1.085000f },
    {  4.865000f,  1.135000f },
    {  4.825000f,  1.155000f },
    { -4.255000f,  3.995000f },
    { -4.995000f,  4.225000f },
    { -5.125000f,  4.265000f },
    { -5.195000f,  4.265000f },
};
/* Boss3View.attackSprite is the exact Sprite "boss_3 43", attack frame 7
 * (11.7647 fps), then the authored RedFlash tween adds 0.2 s.  The boss_3
 * controller chains attack_chage -> attack_chage 0 -> attack, and both
 * chage states play the 0.32 s clip.  State_Boss3_Attack only plays its SE
 * when NowAnimeName() becomes boss_3_attack, i.e. 0.64 s after OnEnter. */
#define BOSS3_ATTACK_CHAGE 0.64f
#define BOSS3_ATTACK_LEN   1.02f
#define BOSS3_FLASH_TWEEN_AT (BOSS3_ATTACK_CHAGE + 7.0f / 11.7647047f)
#define BOSS3_FLASH_AT  (BOSS3_FLASH_TWEEN_AT + 0.2f)
/* State_Boss3_Float checks the hurimuki state's normalizedTime > 1 before it
 * flips localScale and returns to float.  boss_3_hurimuki is 0.5 s and
 * loops, so the turn lasts 1.0 s. */
#define BOSS3_TURN_LEN 1.0f
/* Stage3BossGimmick: chage_kaisi is 3 drawings at 11.111 fps; the looping
 * boss_3_chage is 13 drawings at 16.667 fps.  During each chage loop
 * RedFlashGimmick ramps EffectValue 0 -> 0.15 over 0.2 s.  The authored down
 * tween uses a constant 0 getter, so it snaps back to 0 after the ramp.  Its
 * NextAnime check is NowAnimeTime() >= 6, and NowAnimeTime is the looped
 * state's absolute normalized time, so the six-second point is reached after
 * 6 s, not after six 0.78 s clip loops. */
#define BOSS3_CHAGE_KAISI_DUR (3.0f / 11.111f)
#define BOSS3_CHAGE_DUR (13.0f / 16.667f)
#define BOSS3_CHAGE_ATTACK_TIME 6.0f
#define BOSS3_ATTACK_OKU_LEN 1.02f
#define BOSS3_CHAGE_PULSE 0.15f

#define MAX_ENEMIES 120
#define MAX_NPC_PACKS 6

/* PC StageSelect (level2) screen-space geometry, 960x540, camera
 * (-0.69, -0.49), 100 px per world unit.
 *
 * StageGround is at world (-0.495214, -1.178033).  The three stands are its
 * children at local (-2.589527/-0.174786/2.233214, -0.741967), so their world
 * centres are (-3.084741/-0.670/1.738, -1.920).  Screen x is therefore
 * 240.526/482.0/722.8, not the old 290/531/772: those were the child-local x
 * values and were 50 px too far right.  Screen y is 413.0, not 247/241/237:
 * the old values also ignored the StageGround parent's y offset, leaving the
 * stands 165 px above the player (unreachable).
 *
 * Each stand's EdgeCollider2D is at local y -0.21 (screen y 434) and spans
 * x -0.392581..+0.449719 around its centre.  It is a one-way PlatformEffector2D
 * edge: Udonge double-jumps onto it from the floor at screen y 536.8, then
 * presses X (PC: lands on the stand's trigger and calls onSubmitCngAction). */
static const float STAGE_STAND_CX[3] = { 240.526f, 482.000f, 722.800f };
/* The stand art uses the same upright orientation as the PC SpriteRenderer
 * (m_FlipY is false in the StageSelect scene).  Every Stage1Stand/2/3 has the
 * same PC transform (screen y 413), but the SpriteRenderer is in Simple draw
 * mode, so m_Size does not resize it: each stand uses its own sprite rect and
 * pivot.  The EdgeCollider2D is 0.21 world below the transform, i.e. screen
 * y 434, which is the light circle the player stands on. */
static const float STAGE_STAND_CY[3] = { 413.0f, 413.0f, 413.0f };
static const float STAGE_STAND_W[3] = { 107.0f, 95.0f, 91.0f };
static const float STAGE_STAND_H[3] = { 74.0f, 81.0f, 79.0f };
static const float STAGE_STAND_PIVOT_Y[3] = {
    0.5000000f, 0.4328634f, 0.3954646f
};
#define STAGE_EDGE_Y 434.0f
#define STAGE_EDGE_L(i) (STAGE_STAND_CX[i] - 39.258f)
#define STAGE_EDGE_R(i) (STAGE_STAND_CX[i] + 44.972f)
#define STAGE_FLOOR_Y 536.8f
/* PC StageSelect's GallaryImage: St_D is a 69x49 sprite rect whose transform is
 * (-5.086, -2.89) in the 100 PPU scene.  With the (-0.69,-0.49) camera that is
 * screen centre (40.4, 510).  Its 0.778x1.544 trigger starts the icon hop, and
 * the moveScene trigger at x=-7.18 spans screen x -219..-42: walking off the
 * left edge fades into Gallary.  GalleryOffHit blocks that walk until
 * ClearStageId > 0. */
#define STAGE_GALLERY_SIGN_CX 40.4f
#define STAGE_GALLERY_SIGN_CY 510.0f
/* St_D's authored texture rect is 69x49, but its generated mesh is the tight
 * 69x47 polygon, vertically centred on the transform (vertices y +/- .235).
 * The packed image is that same 69x47 tight mesh, so it draws at the PC
 * transform centre with no padding correction. */
#define STAGE_GALLERY_SIGN_DRAW_DY 0.0f
/* GallaryImage BoxCollider2D: local (-5.0758,-2.8594), size .7784x1.544. */
#define STAGE_GALLERY_TRIG_L 2.5f
#define STAGE_GALLERY_TRIG_R 80.34f
#define STAGE_GALLERY_TRIG_T 429.7f
#define STAGE_GALLERY_TRIG_B 584.1f
#define STAGE_GALLERY_WALK_X (-42.0f)
/* PC Run clip is 8 frames at 12 fps; its animation events are at 0.25 s
 * and 0.583 s in every loop. */
#define STAGE_RUN_CLIP_SEC (8.0f / 12.0f)

/* TileFade texture values, one per 128x64 cell.  The PC shader reveals the
 * 8x8 cells in brightness order, producing the large mosaic transition. */
static const unsigned char fade_tiles[8][8] = {
    {223, 255,  96, 128,  32, 223,  96, 223},
    { 96, 128,  32, 159, 255, 191, 159, 191},
    {255, 223,  64,  96, 159,  32, 223,  96},
    { 64,  96, 223,  32, 191, 255, 128, 223},
    { 32,  64, 255, 191, 128,  64, 191,  64},
    {159, 191, 159, 223,  64, 159,  32, 191},
    {128,  32, 191, 255, 223,  96,  64,  96},
    {255, 159, 128,  64,  96, 128, 255,  32},
};
#define MAX_BULLETS 160
#define MAX_PROPS 64


enum {
    PS_STAND = 0, PS_RUN, PS_CROUCH, PS_JUMP, PS_SHOT_STAND, PS_SHOT_RUN,
    PS_SHOT_AIR, PS_ATK1, PS_ATK2, PS_JUMP_ATK, PS_DAMAGE, PS_DOWN,
    PS_GETUP, PS_FUCK
};

enum {
        ST_TITLE = 0, ST_SELECT, ST_PLAY, ST_PAUSE, ST_CLEAR, ST_GAMEOVER, ST_NO_DATA,
            ST_OPTION, ST_STORY, ST_H, ST_ENDING, ST_GALLERY, ST_INTRO
} ;

/* Why the no-data screen is up.  The two cases must not share copy: a player
 * whose folder exists but whose stage pack failed must not be told the folder
 * could not be created. */
enum { NO_DATA_FOLDER = 0, NO_DATA_PACK = 1 };

typedef struct {
    int id;
    int hp, atk, dmg_flame, muteki;
    float knockback;
    int boss;
    int gameover;
} EnemyStat;

typedef struct {
    int id;
    float x, y, vx, vy;
    int hp, maxhp;
    int core_count;    /* Enemy7: 1 or 2 separately damageable 120 HP weakpoints */
    int core_hp[2];
    int core_alive[2];
    float core_flash_t[2]; /* per-weakpoint red hit reaction */
    int core_move;     /* Enemy7_2's authored coreMoveFlg (lower core bobs) */
    int dir;
    int move_off;       /* PC EnemyData.MoveOffFlame: gates MoveCharaX */
    int knock_t;        /* remaining frames of hit rigid-body velocity */
    float knock_vx, knock_vy;
    unsigned char atk_was[3]; /* trigger-enter state for current attack */
    int dead;
    int spawner;       /* index of the nest that spawned this worm, -1 otherwise */
    int active;        /* boss stays dormant until BossStartEvent */
    int on_ground;
    int boss;
    float shoot_cd;
    float home_x;
    float w, h;
    float art_sx, art_sy;  /* PC sprite rect / current actor-bank frame */
    void *art_pack;       /* bank used to compute art_sx/art_sy */
    float anim_t;
    float step_t;         /* distance walked since the last footstep */
    int ai_state;
    float ai_t;
    int phase;          /* WhiteMon search latch; spider 0=hang,1=fall,2=landed */
    /* Boss2 Jump/Fall/Move step, meaningful only inside its state.
     * Enemy13 reuses the field as wait frames. */
    int move_phase;
    int wait_jump;      /* Boss2 Wait: 1 = next turn Jump, 0 = Auto */
    /* Boss2: one shot per A1/A2/A3 clip, one per NearAttack. */
    int boss2_shot;
    int spawn_cd;
    int jump_frames;
    int gameover;
    int variant;        /* web 1/2/3; spider 1=StartFallFlg, 2=point-foot hopper */
    int spider_hop;     /* Stage 2: all small spiders use the opening hop */
    float base_y;       /* boss1 arm: authored Y before the sine bob */
    float hit_flash_t;  /* 0.14 s red hit glow, visual only */
    float death_t;      /* remaining corpse/break animation time */
    /* Stage-2 authored state clocks.  wait_frames is Stand(60)/Stand(120)
     * and the spider's wait(60)/wait(30); walk_frames is the spider's
     * Random.Range(30, 60) walk; atk_wait is WhiteMon's 300-frame charge;
     * atk_count is State_RedSlime_Attack._atkCounter; shot_flags fires the
     * main and 残尿 air bullets exactly once each. */
    int wait_frames;
    int walk_frames;
    int atk_wait;
    int atk_count;
    int shot_flags;
    /* Boss 3 only: remaining boss_3_hurimuki time.  The PC controller
     * holds the turn state until its normalized time passes 1.0; with the
     * 0.5 s clip that is one full second (two loops). */
    float turn_t;
} Enemy;

typedef struct {
    float x, y, vx, vy;
    float life;
    float age;
    int friendly;
    int dmg;
    int owner;         /* enemy index for hostile shots, -1 otherwise */
    int kind;          /* 0 udonge shot, 1 enemy shot, 2 boss shot, 3 red ball,
                          4 capture web, 5 spider thread, 6 sticky shot,
                          7 Enemy7 magic orb (BomBullet) */
    float gravity;
    float grav_delay;
    float hit_hw;      /* authored collider half-extent, not a point */
    float hit_hh;
    /* RedSlimeBullet and WhiteMonBulletAir land instead of vanishing: the
     * red ball plays its miss drawing on the floor before it is released and
     * the white air shot lies there. */
    int landed;
    float land_t;
    /* WhiteMonBullet/WhiteMonBulletAir colliders are offset from the
     * transform and must damage only on trigger enter, not every frame. */
    float hit_ox, hit_oy;
    /* WhiteMon shot direction.  The flying and landed drawings keep the
     * monster's localScale after vx is cleared on landing. */
    int dir;
    unsigned char player_touch;
} Bullet;

typedef struct {
    int type;          /* 3 heal, 4 breakable wall, 5 fake-Udonge pop, 6 save,
                          7 RedFlashObject trigger, 8 boss-arena wall,
                          9 Stage3BossGimmick fake boss */
    int active;
    int hp;
    float x, y, t;
    float w, h;
    float draw_y;      /* Stage 2 flag visual base; p->y stays the gameplay anchor */
    unsigned char atk_was;
    int phase;         /* type 9: 0 float, 1 charge, 2 attack */
    float phase_t;
    int target_enemy;  /* type 5: clone spawned by this point */
    float tx;          /* type 5: PlayerSeach_Hit trigger centre x */
    int facing;        /* type 9: +1 native left, -1 mirrored right */
    float turn_t;      /* type 9: remaining boss_3_hurimuki time */
} Prop;

typedef struct {
    float x, y, w, h;   /* ProCamera2DRooms Dimensions: centre + size */
} CamRoom;

/* Stage 1 Main Camera ProCamera2DRooms, exactly as authored in level3:
 * room 0 is the lower/left cave, room 1 the upper/right cave.  The rectangles
 * are both the activation area and the camera-centre clamp, so the camera
 * stops at x=66.9 until the player climbs into room 1, then cuts up/right.
 * Both rooms use TransitionDuration=0 (instant transition). */
static const CamRoom STAGE1_ROOMS[] = {
    { 22.249998f, 0.050000f, 89.299980f, 7.500000f },
    { 107.063934f, 7.588335f, 93.699959f, 7.500000f },
};
#define STAGE1_ROOM_COUNT ((int)(sizeof(STAGE1_ROOMS) / sizeof(STAGE1_ROOMS[0])))

/* ProCamera2DRooms in the three boss scenes.  Each boss arena has one room
 * with TransitionDuration=0, so the camera is clamped to the arena for the
 * whole scene (including the death aftermath) exactly like the PC. */
static const CamRoom BOSS_ROOMS[3] = {
    { 0.000000f, -0.050000f, 20.400019f, 7.499997f },   /* level4 */
    { 0.000000f,  0.000000f, 12.000014f, 6.999998f },   /* level6 */
    { 0.000000f,  0.000000f, 24.000023f, 6.399998f },   /* level8 */
};
static const float STAGE3_CAM_OFFSET_X = -0.18f * 9.6f * 0.5f; /* -0.864 */
/* level7 Player root is at y -1.89; the port's spawn G.py is -3.474 after
 * the authored +0.037 foot lift, so the root sits 1.584 above G.py.  The PC
 * CameraTargetView.masterObject is the Player root, not the feet. */
#define STAGE3_CAM_ROOT_DY 1.584f
/* level7 Main Camera serialized local position.  Its ProCamera2D has
 * CenterTargetOnStart = 0, so the PC starts here and glides toward the
 * CameraTargetView child rather than snapping onto the player. */
#define STAGE3_CAM_START_X (-15.16f)
#define STAGE3_CAM_START_Y 0.37f
/* ProCamera2D.Start seeds its previous target from this transform when
 * CenterTargetOnStart is false.  The port must not hold a synthetic height. */
/* level7 CameraBackImage start/end transforms (not level3's values). */
#define STAGE3_BACK_LEFT_X (-22.49f)
#define STAGE3_BACK_RIGHT_X 67.17f


#define MAX_DAMAGE_NUMBERS 32
typedef struct {
    float x, y;      /* PC Spawn position: hit point + (0, 0.2) */
    float ox, oy;    /* DamageNumbersPro lerp offset, random in +/-0.3 */
    float t;
    int value;
    int active;
} DamageNumber;

/* Authored Stage 1 one-shot effects.  EnemyBreak and 死ぬ前光 use the 3x3
 * fire_pixel sheets at a fixed UV cell; Effect紫爆発 uses the 8x8
 * atlas_big_purple sheet animated over particle lifetime. */
#define EFFECT_BREAK    0
#define EFFECT_PRELIGHT 1
#define EFFECT_INTRO    2
#define EFFECT_BIG      3   /* DeathStandard glow */
#define EFFECT_BIG_SPARKS 4
#define EFFECT_RING     5   /* EnemyBreak/Ring: animated atlas_ring 4x4 sheet */
#define EFFECT_HGLOW    6   /* EnemyBreak/HorizontalGlow: glow */
#define EFFECT_SMOKE_RADIAL 7
#define EFFECT_SMOKE_CENTRAL 8
#define EFFECT_MINIFIRE 9      /* UdongeBullet.SetHitFire (15 particle burst) */
#define EFFECT_RECOVERY 10     /* RecoveryEffect root */
#define EFFECT_RECOVERY_GLOW 11 /* RecoveryEffect/BigGlow */
#define EFFECT_RECOVERY_STAR 12 /* RecoveryEffect/BigStar */
#define EFFECT_RECOVERY_FLICK 13 /* RecoveryEffect/Flicks */
#define EFFECT_SAVE 14          /* SavePoint effect root (blue sparkles) */
#define EFFECT_SAVE_STAR 15     /* SavePoint/BigStar */
#define EFFECT_SAVE_GLOW 16     /* SavePoint/BigGlow */
/* Child systems of the authored Stage1Boss explosions.  They share the same
 * sheets as the enemy effects above but have their own prefab scales and
 * lifetimes, so they need distinct kinds. */
#define EFFECT_INTRO_ARCS 17
#define EFFECT_INTRO_TRAIL 18
#define EFFECT_INTRO_SMOKE 19
#define EFFECT_INTRO_GLOW 20
#define EFFECT_INTRO_FLICKS 21
#define EFFECT_PRELIGHT_RING 22
#define EFFECT_PRELIGHT_HGLOW 23
#define EFFECT_LONG_ROOT 24
#define EFFECT_LONG_ARCS 25
#define EFFECT_LONG_SMOKE 26
#define EFFECT_LONG_FLICKS 27
#define EFFECT_LONG_GLOW 28
#define EFFECT_BOSS_DEATH_GLOW 29
#define EFFECT_BOSS_DEATH_SPARKS 30
#define EFFECT_BOSS_DEATH_ARCS 31
#define EFFECT_BOSS_DEATH_RADIAL 32
#define EFFECT_BOSS_DEATH_CENTRAL 33
#define EFFECT_BOSS_DEATH_TRAIL 34
#define MAX_EFFECT_PARTICLES 1024
typedef struct {
    float x, y, vx, vy;
    float t, life, size, rot;
    float delay;            /* authored emission offset (SavePoint rate) */
    unsigned char kind;
    unsigned char active;
} EffectParticle;

static int cam_room = -1;
static float cam_room_wait = 0.0f;
static float cam_room_l = 0.0f, cam_room_r = 0.0f;
static float cam_room_b = 0.0f, cam_room_t = 0.0f;
static int cam_room_bounds = 0;
static int cam_room_snap = 0;

static struct {
    int state;
    int sel;
    int stage_index;
    int exit_flag;
    int warm_repaint_state;  /* load-screen warm-up: repaint this state first */
    Stage stage;
    int loaded;
    float px, py, pvx, pvy;
    float spawn_x, spawn_y;
    float safe_x, safe_y, safe_t;
    float getup_t;
    int on_ground, jumps, facing, crouch;
    int crouch_frames;      /* PC CrouchFlame: >10 enables Surinuke drop */
    float drop_t;           /* remaining 0.5 s of ignored one-way collision */
    int hp, maxhp, invuln, down, down_presses;
    int down_enemy;      /* index of the enemy that actually downed her, -1 none */
    int down_anim;       /* PC picks Down_1/Down_2 once when Down is entered */
    int damage_anim;     /* PC picks Hirumi_1/Hirumi_2 on State_Pl_Damage */
    float shoot_cd, melee_cd, walk_time, down_timer;
    int pstate;
    float pstate_t;
    int pshot_i, p_muzzle_done, p_hit_done;
    int jump_frames;
    int jump_floor_skip;  /* ground jump rising: ignore the floor box */
    float jump_start_y;
    int damage_t;
    int zamen_flame;     /* PC PlayerStateBase._zamenFlame, starts at 60 */
    int zamen_pstate;    /* state object that owns the current timer */
    int down_need, down_funbari;
    /* State_Pl_Fuck's "Fuck" clip has no SpriteRenderer curves, so the last
     * authored pose remains on screen during a capture. */
    int capture_prev_pose;
    float capture_prev_t;
    int p_prev_ground;
    float foot_t;
    float camx, camy;
    float cam_look_x, cam_look_y;  /* PC CameraTargetView lead */
    float cam_smooth_x, cam_smooth_y; /* ProCamera2D smoothed target */
    float cam_prev_tx, cam_prev_ty;   /* SmoothApproach past target */
    /* MoveInColliderBoundaries._cameraCollisionState (Stage 2). */
    int cam_hchk[4], cam_vchk[4];

    int cam_smooth_init;
    int enemies_alive;
    int boss_alive;
    int boss_state;      /* 0 before trigger, 1 intro, 2 fight, 3 dead */
    float boss_intro_t;
    int boss_shown, boss_se_played;
    float boss_path_t;
    float boss_dead_t;
    /* Stage2Boss puts its pre-lights and big explosion at the corpse's
     * current view root + 0.8.  The port follows the falling body instead of
     * freezing the killing-hit point in mid-air. */
    float boss_fx_x, boss_fx_y;
    float boss_camx, boss_camy;
    float boss_light_x0, boss_light_y0;   /* Stage2Boss light tween start */
    float boss_light_t;                   /* Stage2Boss 1.5 s light clock */
    float boss_trig_x, boss_trig_y, boss_trig_hw, boss_trig_hh;
    int boss_has_cam, boss_has_trigger;
    int hud_blink_flg, hud_blink_on;
    int clear_stage;     /* 1..3, PC Clear scene StageId */
    int gallery_sel, gallery_view, gallery_kind, gallery_page;
    int gallery_unlock_all; /* Options: bypass the authored clear gate */
    int gallery_motion;   /* highlighted Select Motion row */
    int gallery_play_motion; /* row whose clip is actually playing */
    int gallery_scroll;   /* first visible Select Motion row */
    int gallery_scale;    /* PC animator localScale: 100 or 200 */
    int gallery_anim_y;   /* PC AnimatorObj Y, including the x1/x2 override */
    int gallery_all_focus; /* Play All button has the viewer focus */
    int gallery_play_all;  /* running the PC capture sequence */
    float gallery_all_t;   /* elapsed time in that sequence */
    float gallery_all_se_t; /* previous clip-local time for SE events */
    char gallery_all_se_clip[48]; /* clip those SE times belong to */
    int gallery_oped_stage; /* 0 image fade-in, 1 text, 2 image fade-out */
    float gallery_oped_t;
    float gallery_oped_fade_a;
    int gallery_oped_all; /* Submit revealed the rest of this page */
    int gallery_gameover; /* game-over scene was opened by the gallery */
    int gallery_gameover_sel;
    int gallery_lock;     /* swallow the submit that opened OP/ED */
    int op_seen, ed_seen;
    int opt_from_pause;
    int fucked;          /* PC SaveData.FuckedEnemyIds bitmask */
    float ending_t;
    int ending_page, ed_lock;
    char ed_text[3][1400];
    int all_open_count;
    int title_prev_right;
    int prev_all_open;
    int fade_state;      /* 0 none, 1 tile cover, 2 tile reveal, 3 hold */
    int fade_white;      /* 1 = white fallback, 0 = PC black prefab colour */
    float fade_t;
    float fade_dur;
    int fade_pending;    /* 1 start game, 3 title, 4 game over,
                          * 5 stage-to-boss SceneMove, 7 gallery/pause exit,
                          * 8 OP/ED back to the gallery grid,
                          * 9 gallery exit back to the title menu,
                          * 15 Stage 3 clear to ED, 16 ED to title,
                          * 18 OP to Stage Select,
                          * 10 game-over scene back to a gallery item,
                          * 11 continue, 12 game-over back to stage select,
                          * 13 StageSelect's walk-off Gallary moveScene,
                          * 14 StageClear submit back to stage select */
    int fade_gameover_id;
    int fade_carry_hp;
    int fade_carry_invuln, fade_carry_damage, fade_carry_saimin;
    int fade_carry_jumps, fade_carry_down_need;
    float fade_carry_pvy;
    int fade_stage_target;
    int fade_gallery_scale; /* preserve viewer size across a loss-scene handoff */
    float goal_x;
    float goal_y, goal_hw, goal_hh;
    int goal_is_box;
    int cleared;
    float time;
    int prev_left, prev_right;
    float shake;
    Enemy enemies[MAX_ENEMIES];
    int nenemies;
    Bullet bullets[MAX_BULLETS];
    int nbullets;
    Prop props[MAX_PROPS];
    int nprops;
    int h_active, h_id, h_loaded, h_break;
    int h_pending;   /* red-slime engulf queued for the end of this frame */
    float h_t, h_gameover_t, h_snd_t;
    int h_snd_i, h_hp, h_phase;
    int h_world;              /* PC in-stage Fuck sequence, not a CG stream */
    int h_enemy, h_enemy_id;  /* capture source in G.enemies */
    float h_zoom_t, h_anim_t;
    float h_hp_drain_t;       /* Boss 2 capture HP drain timer */
    int h_hp_drain_n;         /* Boss 2 capture drains applied so far */
    float h_captor_x;         /* world x of the grabber, for FuckEnd knockback */
    /* Owner-requested capture grounding: a pair that starts in mid-air (a
     * jumping frog touching the downed player) falls with player-weight
     * gravity until the captor root reaches the walkway surface under the
     * captured player.  h_floor_y is that captor-root y. */
    float h_floor_y;
    float h_fall_v;
    int h_settled;
    int red_count, red_dmg_n;
    PackStream hstage;
    unsigned int h_last_tex;
    int h_last_w, h_last_h;
    int gameover_id;
    int gameover_stage;
    int saimin_t, saimin_presses;
    int gauge_key_side;  /* 0 base, 1 left, 2 right, as LevarGachaView */
    float gauge_last_x, gauge_last_y;  /* LevarGachaUI transform.localPosition */
    int prev_crouch, prev_on_ground;
    float crouch_up_t, land_t;
    int h_presses, h_need;
    int fake_h_cam;      /* State_NUdonge_Fuck: OffsetX=0, geometry off */
    int fake_h_count;
    /* Fake Udonge's in-stage Fuck state machine.  h_fake_stage is 0 for the
     * mode's base loop, 1 for H1_1 (H1 only) and 2 after the 450 break. */
    int h_fake_mode, h_fake_stage;
    PackStream hfake;
    int hfake_loaded;
    int web_t;
    /* Boss 2's SpiderWebFlame: Data.Speed *= 0.25 for 180 frames, and the
     * Player/SpiderWebMode child is shown. */
    int web_vis_t;
    /* WhiteMonBullet/WhiteMonBulletAir set PlayerData.SuberuFlame = 420.
     * This is a separate 7 s slip timer, not Boss 2's web. */
    int suberu_t;
    /* GameUiView.zamenImage uses udonge_za-men and fades out over 3 s. */
    float zamen_alpha;
    float zamen_fade_t;
    /* GameUiView CanvasGroup.  Its BoxCollider2D covers the left close-up;
     * OnTriggerEnter2D fades the group to 0.3 over 1 s and OnTriggerExit2D
     * restores 1 over 1 s (GameUiView.cs). */
    float hud_canvas_alpha, hud_fade_start, hud_fade_target, hud_fade_t;
    int hud_trigger_inside;
    /* GameSceneBase calls OnPlayerJumpCk on every enemy from the jump
     * button's started event; the red slime's Stand uses it for its 50%
     * jump reaction. */
    int jump_event;
    /* Enemy7 BomBullet impact bursts.  PC instantiates an independent
     * BulletHitEffect per impact, so keep a short ring instead of one slot;
     * a second orb landing within 1.3 s must not erase the first explosion. */
    float orb_hit_t[4], orb_hit_x[4], orb_hit_y[4];
    int orb_hit_i;
    /* Brief block on a fresh grab right after a tentacle dies.  Without it a
     * lethal trade could start FuckStart for one frame while the corpse was
     * already collapsing, flashing the capture scene on the way to game over. */
    float capture_lock_t;
    float pop_t[POP_EFFECT_SLOTS], pop_x[POP_EFFECT_SLOTS];
    float pop_y[POP_EFFECT_SLOTS];
    int pop_i;
    int checkpoint_stage, checkpoint_valid;
    float checkpoint_x, checkpoint_y;
    char toast[64];
    float toast_t;
    int folder_ok;
    int no_data;
    int no_data_reason;
    float select_px, select_walk_t;
    float select_py, select_vy;
    int select_move_dir;
    int select_walking;
    int select_on_ground, select_jumps, select_jump_frames, select_stand;
    float select_mix[3];
    float select_anim_t;
    int select_transition;
    /* GallaryInView's DOTween hop: while Udonge overlaps the sign trigger the
     * icon rises 0.4 units over 0.5 s and yoyos; on exit it returns over
     * 0.2 s.  Values are in world units, drawn at 100 px per unit. */
    int select_gallery_hop_state;   /* 0 idle, 1 looping, 2 returning */
    float select_gallery_hop_t;
    float select_gallery_hop;
    float select_gallery_hop_lo;    /* yoyo start, as captured by DOMoveY */
    float select_gallery_return_from;
    /* Stage-select sandbox combat.  L1/L2 is the close attack, R1/R2 is
     * fire, and Cross remains jump/confirm, exactly as the Options key card
     * says. */
    int select_pstate;
    float select_pstate_t;
    int select_shot_i, select_muzzle_done;
    float select_muzzle_t;
    float select_muzzle_x, select_muzzle_y;
    int select_muzzle_flip;
    int select_prev_fire;
    PackStream gallery_hstage;
    int gallery_h_loaded;
    PackStream go_stage;
    int go_loaded;
    unsigned int go_last_tex;
    int go_last_w, go_last_h;
    int gallery_from_title; /* Circle returns to the menu that opened it */
    float gallery_anim_t;
    float gallery_view_t;  /* WatchingPhaseView CanvasGroup DOFade(1, .25) */
    int gallery_char_clip;
    int gallery_mon_clip;
    float gallery_mon_t;
    int gallery_mon_prev_side;
    float gallery_char_t;
    int gallery_prev_side;
    PackTexture ui_gameover[17], ui_gameover_frame;
    int ui_gameover_ok[17], ui_gameover_tried[17], ui_gameover_frame_ok;
    PackTexture ui_fate_font;
    int ui_fate_font_ok;
    char go_text[17][512];
    PackTexture ui_bg, ui_logo1, ui_logo2, ui_title_vignette;
    PackTexture ui_version;
    int ui_version_ok;
    PackTexture ui_menu2, ui_menu_gallery, ui_menu_start;
    PackTexture ui_pause_header, ui_pause_labels[5], ui_pause_arrow;
    PackTexture ui_effect_red;
    int ui_effect_red_ok;
    PackTexture ui_intro_port;
    PackTexture ui_intro_dev;
    int ui_intro_ok;
    int intro_phase;
    PackTexture fade_mask;      /* original UI/FadeImg/TileFade */
    int fade_mask_ok;
    float intro_t;

    PackTexture ui_clear_bg, ui_clear_door, ui_clear_title, ui_clear_rays;
    PackTexture ui_clear_udonge, ui_clear_shadow, ui_clear_white;
    /* Stage 3 shows every entry its clear unlocks, not only the one authored
     * PC row.  Slots 0..2 keep the PC art; 3..7 are generated from the exact
     * gallery thumbnails and the same PixelMplus row font. */
    PackTexture ui_clear_icon[3][8];
    int ui_clear_icon_ok[3][8];
    PackTexture ui_gallery_bg, ui_gallery_thumb[17];
    PackTexture ui_gallery_mon[10];
    int ui_gallery_mon_ok[10];
    PackTexture ui_gallery_btn[25];
    int ui_gallery_btn_ok[25];
    PackTexture ui_gallery_whitebtn, ui_gallery_view_bg;
    PackTexture ui_gallery_frame;
    PackTexture ui_gallery_select;
    PackTexture ui_gallery_room, ui_gallery_hdr_monsters, ui_gallery_hdr_gameover;
    PackTexture ui_gallery_hdr_others, ui_gallery_motion_title;
    PackTexture ui_gallery_x1, ui_gallery_x2;
#define GALLERY_MOTION_LABEL_COUNT 31
    PackTexture ui_gallery_motion_label[GALLERY_MOTION_LABEL_COUNT];
    int ui_gallery_motion_label_ok[GALLERY_MOTION_LABEL_COUNT];
    PackTexture ui_gallery_full;
    int ui_gallery_thumb_ok[17], ui_gallery_full_ok;
    PackTexture ui_ed_page[4];
    int ui_ed_ok[4];
    PackTexture ui_oped_text[6];
    int ui_oped_text_ok[6];
    int ui_clear_ok, ui_gallery_ok;
    PackTexture ui_story, ui_story2;
    PackTexture ui_stage_panel[3], ui_stage_stand[3], ui_stage_char, ui_stage_keepout;
    PackTexture ui_stage_sign;
    PackTexture ui_stage_names[3], ui_stage_go;
    PackTexture ui_hud_tatie, ui_hud_hp_bg, ui_hud_hp_life, ui_hud_hp_frame;
    PackTexture ui_gage_base, ui_gage_bar, ui_key_base, ui_key_left, ui_key_right;
    int ui_gage_ok;
    PackTexture ui_save, ui_boss_web, ui_zamen;
    PackTexture ui_hud_tatie_hurt, ui_hud_tatie_low, ui_hud_tatie_saimin;
    PackTexture ui_hud_tatie_damage;
    int ui_hud_tatie_damage_ok;
    PackTexture ui_hud_tatie_blink;
    PackTexture ui_damage_digits;
    int ui_damage_digits_ok;
    PackTexture ui_effect_break, ui_effect_prelight, ui_effect_intro;
    PackTexture ui_effect_glow;
    PackTexture ui_effect_ring, ui_effect_smoke, ui_effect_modular;
    PackTexture ui_shot_fire, ui_recovery_fx, ui_enemy7_orb, ui_attack_effect;
    PackTexture ui_save_effect;
    int ui_shot_fire_ok, ui_recovery_fx_ok, ui_enemy7_orb_ok, ui_attack_effect_ok;
    int ui_save_effect_ok;
    int ui_effect_ok;
    /* UdongeAttack/shot muzzle: the prefab's 15-sample Attackeffect
     * animation at the PC shotAttackPostion, matching its 0.5 scale,
     * 0.533 alpha and 0.233333 s event timing. */
    float muzzle_t, muzzle_x, muzzle_y;
    int muzzle_flip;
    int boss_enemy;
    int boss_fx_step;
    /* StageClear timeline: 2.75 s gallery-open signal, prompt/continue at
     * 4.0 s, and the one-shot gallery burst drawn over the result screen. */
    int clear_fx_done;
    float clear_fx_t;
    float clear_reveal_t;   /* StageClear.In FadeOut(0.3) still revealing */
    PackTexture ui_tatie_idle[10], ui_tatie_blink[10];
    PackTexture ui_tatie_hurt[8], ui_tatie_low[10], ui_tatie_saimin[7];
    int ui_tatie_idle_ok, ui_tatie_blink_ok;
    int ui_tatie_hurt_ok, ui_tatie_low_ok, ui_tatie_saimin_ok;
    int hud_anim_clip;
    float hud_anim_start;
    int ui_hud_tatie_hurt_ok, ui_hud_tatie_low_ok;
    int ui_hud_tatie_saimin_ok;
    int ui_hud_tatie_blink_ok;
    PackTexture ui_opt_title, ui_opt_audio, ui_opt_back;
    PackTexture ui_opt_bgm, ui_opt_se, ui_opt_keybox;
    PackTexture ui_opt_gallery_unlock, ui_opt_gallery_lock;
    PackTexture ui_key_jump, ui_key_close, ui_key_fire, ui_key_menu;
    PackTexture ui_key_ok, ui_key_cancel, ui_key_cross, ui_key_circle;
    PackTexture ui_key_start, ui_key_r1, ui_key_triangle;
    int ui_title_ok, ui_title_vignette_ok;
    int ui_menu3_ok;
    int ui_pause_ok;
    int ui_option_ok, ui_key_labels_ok, ui_story_ok, ui_story2_ok, ui_stage_ok, ui_hud_ok;
    char story_text[2048];
    char story_text2[2048];
    int story_page;
    int story_lock;
    float story_t;
    int opt_sel;        /* 0 BGM, 1 SE, 2 Gallery lock, 3 Back */
    int bgm_volume, se_volume;
    float title_anim;   /* seconds since the title screen appeared */
    int opt_prev_up, opt_prev_down, opt_prev_left, opt_prev_right;
    float flash_t;          /* Stage3Boss RedFlashGimmick elapsed */
    int flash_on;
    float flash_trig;       /* Stage3Boss RedFlashObject remaining */
    float fake_flash_t;     /* Stage3BossGimmick RedFlashGimmick elapsed */
    int fake_flash_on;
    float fake_flash_trig;  /* Stage3BossGimmick RedFlashObject remaining */
    float redflash_pulse;   /* Stage3BossGimmick chage-loop red light peak */
    DamageNumber damage_numbers[MAX_DAMAGE_NUMBERS];
    EffectParticle effect_particles[MAX_EFFECT_PARTICLES];
} G;

/* VPK-only credit line for the developer's Unity card.  This is loaded on the
 * first developer-card frame and released with the other launch art. */
static PackTexture g_intro_credit;
static int g_intro_credit_tried;

/* level5 (Stage 2) is the only stage whose Main Camera carries
 * ProCamera2DGeometryBoundaries instead of ProCamera2DRooms: the camera's
 * motion is limited against the colliders on BoundariesLayerMask (level 29).
 * Those six MapGeometry BoxColliders are the tunnel's walls, ceiling and
 * floor/pit slabs, read from the level5 scene.  level5 enables no numeric
 * boundary and has no rooms, so this geometry clamp is the *only* thing that
 * stops the PC camera from showing the unpainted area past the left wall or
 * under the walkway when Udonge turns back at the start. */
static const float STAGE2_CAM_BOXES[][4] = {
    { -23.521f,   4.295f, 91.225f,   5.384f },  /* MapGeometry (10) ceiling */
    { -23.520f, -16.068f, 22.388f,  -4.439f },  /* MapGeometry (7) lower left */
    { -23.520f,  -5.447f, -22.520f,  5.296f },  /* MapGeometry (6) left wall */
    { 21.315f, -16.051f, 63.002f, -15.114f },   /* MapGeometry (8) floor */
    { 61.872f, -16.039f, 91.208f,  -9.132f },   /* MapGeometry (9) lower right */
    { 90.402f, -16.043f, 91.215f,   5.383f },   /* MapGeometry (11) right wall */
};
#define STAGE2_CAM_BOX_COUNT \
    ((int)(sizeof(STAGE2_CAM_BOXES) / sizeof(STAGE2_CAM_BOXES[0])))

/* level7 also carries ProCamera2DGeometryBoundaries with
 * BoundariesLayerMask = MapGeometry (1<<29).  The four authored 3D
 * BoxColliders are the same world AABBs the 2D ray pass uses.  Without the
 * clamp the camera can leave the corridor and the player walks out of view. */
static const float STAGE3_CAM_BOXES[][4] = {
    { -23.51995f, -5.44720f, -22.40285f,  6.47420f },  /* (6) left wall */
    {  -0.50135f,  6.18905f, 114.24515f, 11.11275f },  /* (10) ceiling */
    {  -0.50000f, -15.86795f, 91.04580f, -4.85885f },  /* (7) lower floor */
    /* (9) is the authored invisible collision wall; the camera's visible
     * right bound is StageRightPoint 67.17, not this box. */
    {  90.20845f, -15.83920f, 114.22795f, 15.48940f },  /* (9) right wall */
};
#define STAGE3_CAM_BOX_COUNT \
    ((int)(sizeof(STAGE3_CAM_BOXES) / sizeof(STAGE3_CAM_BOXES[0])))

static const float (*g_cam_bound_boxes)[4] = STAGE2_CAM_BOXES;
static int g_cam_bound_count = STAGE2_CAM_BOX_COUNT;

/* level5 Ground/HitBox/Field_Bullet/精液フィールド, from the authored
 * PolygonCollider2D.  SeiekiField sets ZamenDmgFlg while the player overlaps
 * this trigger; PlayerStateBase.ExUpdate then drains 1 HP after 60 frames and
 * every 30 frames after that, never below 1 HP. */
static const float STAGE2_FIELD_POLY[][2] = {
    { 41.2645f, -13.3317f }, { 41.0547f, -12.9408f },
    { 36.6978f, -13.0016f }, { 36.6691f, -13.1214f },
    { 36.6405f, -13.3773f }, { 37.7641f, -13.6166f },
    { 40.4816f, -13.6375f }, { 49.9444f, -13.7104f },
    { 50.1314f, -13.4153f }
};
#define STAGE2_FIELD_POINTS \
    ((int)(sizeof(STAGE2_FIELD_POLY) / sizeof(STAGE2_FIELD_POLY[0])))

/* level5 マップ用ライト/Point Light 2D (n): 86 white point lights, intensity
 * 1.0, inner radius 0, outer 0.33, falloffIntensity 0.5.  These are the exact
 * authored transforms from build/pc_cave/level5_bulbs.txt (the same dump as
 * level5_lights_all.txt); the light map adds each dot to the player light. */
#define STAGE2_LIGHT_COUNT 86
static const float STAGE2_LIGHTS[][2] = {
    {-18.6940f, -1.7476f}, {-18.4490f, -1.7916f}, {-14.9660f, -1.3016f}, {-14.7280f, -1.2866f},
    {-13.1910f, -0.6036f}, {-12.7380f, -0.6556f}, {-11.7040f, -2.3266f}, {-11.4800f, -2.3436f},
    {-11.2090f, -2.3296f}, {-9.9070f, -0.6566f}, {-9.7020f, -0.6396f}, {-9.5610f, -0.6936f},
    {-9.3830f, -0.6396f}, {-8.4250f, -1.5626f}, {-7.6680f, -1.1906f}, {-5.7610f, -1.3086f},
    {-5.1180f, -1.2476f}, {-2.5610f, -1.2636f}, {-1.0350f, -1.3186f}, {1.6640f, -1.9566f},
    {1.7890f, -1.1716f}, {3.0920f, -1.2316f}, {3.3050f, -1.2156f}, {6.8960f, -0.9916f},
    {7.3900f, -1.0046f}, {9.5100f, -0.3086f}, {9.9720f, -0.3346f}, {12.0590f, -0.2956f},
    {12.3190f, -0.3416f}, {12.5920f, -0.3216f}, {13.6320f, -0.8746f}, {16.5510f, -0.9006f},
    {16.7850f, -0.8876f}, {17.0260f, -0.9136f}, {17.2860f, -0.9206f}, {17.5530f, -0.9406f},
    {26.1130f, -1.5306f}, {26.7750f, -1.4466f}, {27.7350f, -1.4636f}, {27.9820f, -1.5476f},
    {29.8340f, -2.4796f}, {30.0700f, -2.4516f}, {33.5150f, -1.5256f}, {33.9490f, -1.5336f},
    {33.9750f, -12.3896f}, {34.2070f, -12.4026f}, {34.3420f, -6.3966f}, {34.5010f, -12.3776f},
    {34.6420f, -6.4046f}, {34.8670f, -6.3466f}, {35.5220f, -12.7036f}, {39.9320f, -12.5736f},
    {42.4850f, -12.1506f}, {43.1880f, -12.0546f}, {48.6750f, -6.6796f}, {48.9650f, -6.7296f},
    {51.1250f, -2.9896f}, {51.2350f, -12.1596f}, {51.3450f, -2.9896f}, {51.4720f, -12.2586f},
    {51.8650f, -2.9296f}, {52.3150f, -2.9496f}, {55.1580f, -11.7246f}, {56.7000f, -11.7546f},
    {64.7550f, -2.9696f}, {65.4050f, -3.2296f}, {65.9150f, -3.7696f}, {66.0650f, -5.1696f},
    {67.8400f, -3.8596f}, {68.0630f, -3.9376f}, {71.0900f, -6.8596f}, {71.2450f, -6.9176f},
    {72.1380f, -4.2996f}, {72.3510f, -4.2606f}, {72.7000f, -4.2796f}, {73.0200f, -6.8306f},
    {75.1150f, -5.5396f}, {78.3050f, -3.7596f}, {78.5850f, -3.8496f}, {79.4750f, -5.2396f},
    {79.7450f, -5.4396f}, {82.6050f, -5.3596f}, {82.8050f, -5.5696f}, {83.2450f, -5.6696f},
    {86.3750f, -4.0396f}, {86.9650f, -3.7596f},
};

/* CameraTargetView raycasts layer 1024, whose Ground_Hit polygon fills the
 * rock behind the left wall.  A downward ray that starts inside that polygon
 * reports a hit, so the PC target holds its +0.8 stand lead instead of tilting
 * down.  The port's walk grid does not store the wall interior, so test the
 * authored MapGeometry boxes here.  Without this the look target drops to
 * -1.5 at the start wall and the camera reveals the unpainted pit below. */
static int stage2_cam_solid_at(float x, float y0, float y1)
{
    for (int i = 0; i < STAGE2_CAM_BOX_COUNT; i++) {
        const float *b = STAGE2_CAM_BOXES[i];
        if (x >= b[0] && x <= b[2] && y1 >= b[1] && y0 <= b[3]) return 1;
    }
    return 0;
}

/* level5's Main Camera transform, serialized at (-14.76, 1.26); its
 * ProCamera2D has CenterTargetOnStart = 0, so the PC camera begins there. */
#define STAGE2_CAM_START_X (-14.76f)
#define STAGE2_CAM_START_Y 1.26f

/* PC ProCamera2DGeometryBoundaries -> MoveInColliderBoundaries, ported 1:1
 * from build/decompiled/Com.LuisPedroFonseca.ProCamera2D/
 * MoveInColliderBoundaries.cs over Stage 2's six axis-aligned MapGeometry
 * BoxColliders.  It is not an overlap resolver: every ray uses Unity's
 * semantics (a ray that starts inside a collider reports no hit), the four
 * view corners are probed first and can force a 0.1 push along an axis the
 * camera is not moving on, and each axis move is limited to the nearest hit
 * minus the authored 0.2 compensation.  ``G.cam_hchk``/``G.cam_vchk`` are the
 * persistent _cameraCollisionState corner flags (H then V, in the .cs call
 * order 0 BottomLeft, 1 BottomRight, 2 TopLeft, 3 TopRight); they shrink the
 * first/last ray of the next axis move, survive across frames like the
 * component instance and are cleared per stage. */

/* Physics.Raycast against the boundary boxes: nearest entry point in world
 * units plus its face normal.  A ray whose origin is inside a box skips it,
 * exactly like Unity's convex-collider raycast. */
static int cam_bound_ray(float ox, float oy, float dx, float dy, float dist,
                         float *hit_x, float *hit_y,
                         float *nrm_x, float *nrm_y)
{
    float best = dist;
    int found = 0;
    for (int i = 0; i < g_cam_bound_count; i++) {
        const float *b = g_cam_bound_boxes[i];
        float tmin = -1.0e30f, tmax = 1.0e30f;
        int axis = -1;
        float sign = 0.0f;
        if (fabsf(dx) < 1.0e-6f) {
            if (ox <= b[0] || ox >= b[2]) continue;
        } else {
            float t1 = (b[0] - ox) / dx, t2 = (b[2] - ox) / dx;
            float near_t = fminf(t1, t2), far_t = fmaxf(t1, t2);
            if (near_t > tmin) {
                tmin = near_t;
                axis = 0;
                sign = (t1 < t2) ? -1.0f : 1.0f;
            }
            if (far_t < tmax) tmax = far_t;
        }
        if (fabsf(dy) < 1.0e-6f) {
            if (oy <= b[1] || oy >= b[3]) continue;
        } else {
            float t1 = (b[1] - oy) / dy, t2 = (b[3] - oy) / dy;
            float near_t = fminf(t1, t2), far_t = fmaxf(t1, t2);
            if (near_t > tmin) {
                tmin = near_t;
                axis = 1;
                sign = (t1 < t2) ? -1.0f : 1.0f;
            }
            if (far_t < tmax) tmax = far_t;
        }
        if (tmax < 0.0f || tmin < 0.0f || tmin > dist) continue;
        if (found && tmin >= best) continue;
        found = 1;
        best = tmin;
        *hit_x = ox + dx * tmin;
        *hit_y = oy + dy * tmin;
        *nrm_x = axis == 0 ? sign : 0.0f;
        *nrm_y = axis == 1 ? sign : 0.0f;
    }
    return found;
}

/* MoveInAxis: 3 rays from the leading corner, limited by the nearest hit.
 * Both the ray grid step and the 0.2 compensation are the serialized
 * defaults (TotalHorizontalRays/VerticalRays = 3). */
static float cam_bound_axis(float delta, int horiz, const float *corner)
{
    int positive = delta > 0.0f;
    float dist = fabsf(delta) + 0.2f;
    int nray = 3;
    float step = (horiz ? (VIEW_H / PPU) : (VIEW_W / PPU)) / (float)(nray - 1);
    float best = -1.0e30f;
    int found = 0;
    for (int i = 0; i < nray; i++) {
        float px = corner[0], py = corner[1];
        if (horiz) py += (float)i * step;
        else px += (float)i * step;
        if (horiz) {
            if ((positive && G.cam_vchk[1] && i == 0) ||
                (!positive && G.cam_vchk[0] && i == 0)) py += 0.2f;
            if ((positive && G.cam_vchk[3] && i == nray - 1) ||
                (!positive && G.cam_vchk[2] && i == nray - 1)) py -= 0.2f;
        } else {
            if ((positive && G.cam_hchk[2] && i == 0) ||
                (!positive && G.cam_hchk[0] && i == 0)) px += 0.2f;
            if ((positive && G.cam_hchk[3] && i == nray - 1) ||
                (!positive && G.cam_hchk[1] && i == nray - 1)) px -= 0.2f;
        }
        float hx, hy, nx, ny;
        if (!cam_bound_ray(px, py, horiz ? (positive ? 1.0f : -1.0f) : 0.0f,
                           horiz ? 0.0f : (positive ? 1.0f : -1.0f),
                           dist, &hx, &hy, &nx, &ny)) continue;
        /* The library's own nearest-hit guard, kept verbatim: it compares the
         * running best against both hit components. */
        if ((!(horiz && found) || !positive || !(best <= hx)) &&
            (positive || !(best >= hx)) &&
            (!found || !positive || !(best <= hy)) &&
            (positive || !(best >= hy))) {
            found = 1;
            delta = (horiz ? hx - px : hy - py) + (positive ? -0.2f : 0.2f);
            best = horiz ? hx : hy;
        }
    }
    return delta;
}

/* MoveInAxis starts its ray grid at the corner the movement heads toward:
 * BottomRight/BottomLeft for horizontal, TopLeft/BottomLeft for vertical. */
static void cam_axis_corner(int horiz, float sign, float cx, float cy,
                            float halfw, float halfh, float *corner)
{
    if (horiz) {
        corner[0] = cx + (sign > 0.0f ? halfw : -halfw);
        corner[1] = cy - halfh;
    } else {
        corner[0] = cx - halfw;
        corner[1] = cy + (sign > 0.0f ? halfh : -halfh);
    }
}

/* Move(): corner probes (with the library's forced 0.1 nudge when the delta
 * on the blocked axis is zero) followed by the per-axis clamp.  The camera
 * position is passed in so the probe origins are its current position, like
 * CameraTransform.localPosition in UpdateRaycastOrigins. */
static void geom_camera_clamp(float *dx, float *dy, float cx, float cy)
{
    if (g_cam_bound_count <= 0) return;
    float halfw = VIEW_W / (2.0f * PPU);
    float halfh = VIEW_H / (2.0f * PPU);
    const float hsign[4] = { -1.0f, 1.0f, -1.0f, 1.0f };
    const float vsign[4] = { -1.0f, -1.0f, 1.0f, 1.0f };
    float corner[2];
    for (int i = 0; i < 4; i++) {
        float rx = (i & 1 ? halfw : -halfw), ry = (i & 2 ? halfh : -halfh);
        float mag = sqrtf(rx * rx + ry * ry);
        float hx, hy, nx, ny;
        if (!cam_bound_ray(cx, cy, rx / mag, ry / mag, mag + 0.01f + 0.5f,
                           &hx, &hy, &nx, &ny)) {
            G.cam_hchk[i] = G.cam_vchk[i] = 0;
            continue;
        }
        if (fabsf(nx) > fabsf(ny)) {
            G.cam_hchk[i] = !G.cam_vchk[i];
            if (*dx == 0.0f) {
                cam_axis_corner(1, hsign[i], cx, cy, halfw, halfh, corner);
                *dx = cam_bound_axis(0.1f * hsign[i], 1, corner);
            }
        } else {
            G.cam_vchk[i] = !G.cam_hchk[i];
            if (*dy == 0.0f) {
                cam_axis_corner(0, vsign[i], cx, cy, halfw, halfh, corner);
                *dy = cam_bound_axis(0.1f * vsign[i], 0, corner);
            }
        }
    }
    if (*dx != 0.0f) {
        cam_axis_corner(1, *dx, cx, cy, halfw, halfh, corner);
        *dx = cam_bound_axis(*dx, 1, corner);
    }
    if (*dy != 0.0f) {
        cam_axis_corner(0, *dy, cx, cy, halfw, halfh, corner);
        *dy = cam_bound_axis(*dy, 0, corner);
    }
}


/* DamageNumbersPro: Spawn(position + (0,0.2), number).  The prefab uses a
 * one-second lifetime, a +/-0.3 random lerp offset at speed 5, scale 3->1 / .4
 * fades and a 0.5-unit horizontal offset fade.  The font is PixelMplus12 SDF
 * at 5 pt with the authored cspace/size tags (2.25 pt final), centered. */
static unsigned int g_damage_seed = 0x9E3779B9u;
static float damage_random01(void)
{
    g_damage_seed = g_damage_seed * 1664525u + 1013904223u;
    return (float)(g_damage_seed >> 8) / 16777216.0f;
}

static void damage_number_spawn(float x, float y, int value)
{
    int slot = -1;
    float oldest = -1.0f;
    for (int i = 0; i < MAX_DAMAGE_NUMBERS; i++) {
        if (!G.damage_numbers[i].active) { slot = i; break; }
        if (G.damage_numbers[i].t > oldest) {
            oldest = G.damage_numbers[i].t;
            slot = i;
        }
    }
    if (slot < 0) return;
    DamageNumber *d = &G.damage_numbers[slot];
    d->active = 1;
    d->value = value;
    d->x = x;
    d->y = y + 0.2f;
    d->t = 0.0f;
    /* Visual-only RNG: do not perturb gameplay AI/spawn randomness. */
    d->ox = damage_random01() * 0.6f - 0.3f;
    d->oy = damage_random01() * 0.6f - 0.3f;
}

/* Visual-only effect RNG, separate from gameplay AI randomness. */
static unsigned int g_effect_seed = 0x51ED270Bu;
static float effect_random01(void)
{
    g_effect_seed = g_effect_seed * 1664525u + 1013904223u;
    return (float)(g_effect_seed >> 8) / 16777216.0f;
}

static void effect_burst(float x, float y, int kind)
{
    int count = 45;
    if (kind == EFFECT_INTRO) count = 9;
    if (kind == EFFECT_BIG || kind == EFFECT_RING || kind == EFFECT_HGLOW)
        count = 1;
    if (kind == EFFECT_BIG_SPARKS) count = 25;
    if (kind == EFFECT_SMOKE_RADIAL) count = 40;
    if (kind == EFFECT_SMOKE_CENTRAL) count = 25;
    if (kind == EFFECT_INTRO_ARCS || kind == EFFECT_LONG_ARCS) count = 7;
    if (kind == EFFECT_INTRO_TRAIL) count = 7;
    if (kind == EFFECT_INTRO_SMOKE || kind == EFFECT_LONG_SMOKE) count = 30;
    if (kind == EFFECT_INTRO_GLOW || kind == EFFECT_LONG_GLOW ||
        kind == EFFECT_PRELIGHT_RING || kind == EFFECT_PRELIGHT_HGLOW ||
        kind == EFFECT_BOSS_DEATH_GLOW)
        count = 1;
    if (kind == EFFECT_INTRO_FLICKS) count = 30 + (int)(effect_random01() * 6.0f);
    if (kind == EFFECT_LONG_ROOT) count = 20;   /* authored 20.55 burst */
    if (kind == EFFECT_LONG_FLICKS) count = 30 + (int)(effect_random01() * 87.0f);
    if (kind == EFFECT_BOSS_DEATH_SPARKS) count = 25;
    if (kind == EFFECT_BOSS_DEATH_ARCS) count = 6;
    if (kind == EFFECT_BOSS_DEATH_RADIAL) count = 40;
    if (kind == EFFECT_BOSS_DEATH_CENTRAL) count = 25;
    if (kind == EFFECT_BOSS_DEATH_TRAIL) count = 6;   /* SmokeArcs birth sub-emitter */
    if (kind == EFFECT_MINIFIRE) count = 15;
    if (kind == EFFECT_RECOVERY) count = 40;
    if (kind == EFFECT_RECOVERY_STAR) count = 15;
    if (kind == EFFECT_RECOVERY_FLICK) count = 45;
    if (kind == EFFECT_RECOVERY_GLOW) count = 1;
    if (kind == EFFECT_SAVE) count = 8;
    if (kind == EFFECT_SAVE_STAR) count = 10;
    if (kind == EFFECT_SAVE_GLOW) count = 1;
    for (int i = 0; i < count; i++) {
        int slot = -1;
        for (int j = 0; j < MAX_EFFECT_PARTICLES; j++) {
            if (!G.effect_particles[j].active) { slot = j; break; }
        }
        if (slot < 0) slot = (int)(effect_random01() * MAX_EFFECT_PARTICLES);
        EffectParticle *p = &G.effect_particles[slot];
        float a = effect_random01() * 2.0f * M_PI;
        float speed = 0.0f, radius = 0.0f, life = 1.0f, size = 1.0f;
        float delay = 0.0f;
        if (kind == EFFECT_INTRO) {
            speed = (7.0f + effect_random01() * 5.0f) * 0.30f;
            life = 0.2f + effect_random01() * 0.2f;
            size = (2.1f + effect_random01() * 0.5f) * 0.30f;
            radius = 0.15f * 0.30f;
        } else if (kind == EFFECT_BIG) {
            /* BigDeathEffect/DeathStandard root glow: one particle, .25 s,
             * startSize 8 under the authored .6 scale. */
            life = 0.25f;
            size = 8.0f * 0.60f;
        } else if (kind == EFFECT_BIG_SPARKS) {
            /* DeathStandard/Sparks: 25 particles, lifetime .4-1,
             * speed 12-30, size 1.2-1.5, radius .6, gravity .5. */
            speed = (12.0f + effect_random01() * 18.0f) * 0.60f;
            life = 0.4f + effect_random01() * 0.6f;
            size = (1.2f + effect_random01() * 0.3f) * 0.60f;
            radius = 0.60f * 0.60f;
        } else if (kind == EFFECT_RING) {
            /* EnemyBreak/Ring: one animated 4x4 Ring particle, .3 s, size 8. */
            life = 0.30f;
            size = 8.0f * 0.25f;
        } else if (kind == EFFECT_HGLOW) {
            /* EnemyBreak/HorizontalGlow: .45 s, size 11. */
            life = 0.45f;
            size = 11.0f * 0.25f;
        } else if (kind == EFFECT_SMOKE_RADIAL) {
            /* DeathStandard/SmokeRadial: 40 particles, .6-1 s,
             * speed 12-20, radius 1.4, size 2-2.5, gravity -.3. */
            speed = (12.0f + effect_random01() * 8.0f) * 0.60f;
            life = 0.6f + effect_random01() * 0.4f;
            size = (2.0f + effect_random01() * 0.5f) * 0.60f;
            radius = 1.4f * 0.60f;
        } else if (kind == EFFECT_SMOKE_CENTRAL) {
            /* DeathStandard/SmokeCentral: 25 particles, .4-.7 s,
             * speed 2-8, radius .4, size 2.2-2.6, gravity -.3. */
            speed = (2.0f + effect_random01() * 6.0f) * 0.60f;
            life = 0.4f + effect_random01() * 0.3f;
            size = (2.2f + effect_random01() * 0.4f) * 0.60f;
            radius = 0.4f * 0.60f;
        } else if (kind == EFFECT_MINIFIRE) {
            /* UdongeBullet's MiniFire: one burst of 15, lifetime .1-.3,
             * speed 15-25, size .9-1.2, root scale .300. */
            speed = (15.0f + effect_random01() * 10.0f) * 0.30f;
            life = 0.1f + effect_random01() * 0.2f;
            size = (0.9f + effect_random01() * 0.3f) * 0.30f;
            radius = 0.08f;
        } else if (kind == EFFECT_RECOVERY) {
            /* RecoveryEffect root: one 40-particle burst, lifetime .4-2.0,
             * speed 5-17, size 1.4-1.7, shape radius .10, all under the
             * prefab's .300 scale.  Size curve holds 1 through .861244,
             * then falls to .482456. */
            speed = (5.0f + effect_random01() * 12.0f) * 0.30f;
            life = 0.4f + effect_random01() * 1.6f;
            size = (1.4f + effect_random01() * 0.3f) * 0.30f;
            radius = 0.10f * 0.30f;
        } else if (kind == EFFECT_RECOVERY_STAR) {
            /* BigStar: 15 burst, lifetime .7-1.3, speed 4, size 2,
             * shape radius .75, prefab scale .300. */
            speed = 4.0f * 0.30f;
            life = 0.7f + effect_random01() * 0.6f;
            size = 2.0f * 0.30f;
            radius = 0.75f * 0.30f;
        } else if (kind == EFFECT_RECOVERY_FLICK) {
            /* Flicks: 45 burst, lifetime .15-.4, speed 4-14,
             * size 1.2-2, shape radius .75, prefab scale .300. */
            speed = (4.0f + effect_random01() * 10.0f) * 0.30f;
            life = 0.15f + effect_random01() * 0.25f;
            size = (1.2f + effect_random01() * 0.8f) * 0.30f;
            radius = 0.75f * 0.30f;
        } else if (kind == EFFECT_RECOVERY_GLOW) {
            /* RecoveryEffect/BigGlow: one .35 s, size-5 green-tinted atlas
             * particle (renderer maxSize .5). */
            life = 0.35f;
            size = 5.0f * 0.30f;
        } else if (kind == EFFECT_SAVE) {
            /* SavePoint root: 25/s for the prefab's .30 s duration, lifetime
             * .4-2.0, speed .2-.5, size 1.4-1.7, shape radius 1, under the
             * authored .7 root scale.  Emit at the PC rate, not all at once. */
            speed = (0.2f + effect_random01() * 0.3f) * 0.70f;
            life = 0.4f + effect_random01() * 1.6f;
            size = (1.4f + effect_random01() * 0.3f) * 0.70f;
            radius = 1.0f * 0.70f;
            delay = (float)i / 25.0f;
        } else if (kind == EFFECT_SAVE_STAR) {
            /* SavePoint/BigStar: 34.69/s, lifetime .7-1.3, speed 1,
             * size 1, shape radius .75, root scale .7. */
            speed = 1.0f * 0.70f;
            life = 0.7f + effect_random01() * 0.6f;
            size = 1.0f * 0.70f;
            radius = 0.75f * 0.70f;
            delay = (float)i / 34.69f;
        } else if (kind == EFFECT_SAVE_GLOW) {
            /* SavePoint/BigGlow: one .5 s, size-4 blue-tinted atlas particle
             * (renderer maxSize .5). */
            life = 0.5f;
            size = 4.0f * 0.70f;
        } else if (kind == EFFECT_PRELIGHT) {
            /* 死ぬ前光 root: 45, sphere radius 1.0, prefab scale .30. */
            speed = (8.0f + effect_random01() * 6.0f) * 0.30f;
            life = 0.4f + effect_random01() * 0.2f;
            size = (1.5f + effect_random01() * 0.5f) * 0.30f;
            radius = 1.0f * 0.30f;
        } else if (kind == EFFECT_INTRO_ARCS) {
            /* Effect紫爆発/SmokeArcs: 7, .45-.9 s, 35-55, radius .01. */
            speed = (35.0f + effect_random01() * 20.0f) * 0.30f;
            life = 0.45f + effect_random01() * 0.45f;
            size = (1.8f + effect_random01() * 1.0f) * 0.30f;
            radius = 0.01f * 0.30f;
        } else if (kind == EFFECT_INTRO_TRAIL) {
            /* Effect紫爆発/SmokeTrail: 7 stationary puffs, .6-.7 s. */
            speed = 0.0f;
            life = 0.6f + effect_random01() * 0.1f;
            size = (1.8f + effect_random01() * 1.0f) * 0.30f;
            /* SmokeArcs' birth sub-emitter starts on the arc source, not at
             * the shape's unused .8 radius. */
            radius = 0.01f * 0.30f;
        } else if (kind == EFFECT_INTRO_SMOKE) {
            /* Effect紫爆発/Smoke: 30, .7-1.2 s, 3-9, radius .8. */
            speed = (3.0f + effect_random01() * 6.0f) * 0.30f;
            life = 0.7f + effect_random01() * 0.5f;
            size = (1.8f + effect_random01() * 1.0f) * 0.30f;
            radius = 0.80f * 0.30f * effect_random01();
        } else if (kind == EFFECT_INTRO_GLOW) {
            /* Effect紫爆発/BigGlow: one .30 s size-9 particle. */
            speed = 0.0f;
            life = 0.30f;
            size = 9.0f * 0.30f;
            radius = 0.10f * 0.30f;
            p->rot = effect_random01();
        } else if (kind == EFFECT_INTRO_FLICKS) {
            /* Effect紫爆発/Flicks: 30-35, .4-.7 s, 5.6-7, radius .6. */
            speed = (5.6f + effect_random01() * 1.4f) * 0.30f;
            life = 0.40f + effect_random01() * 0.30f;
            size = (1.0f + effect_random01() * 0.2f) * 0.30f;
            radius = 0.60f * 0.30f * effect_random01();
        } else if (kind == EFFECT_PRELIGHT_RING) {
            /* 死ぬ前光/Ring: one size-8, .30 s ring at prefab scale .30. */
            speed = 0.0f;
            life = 0.30f;
            size = 8.0f * 0.30f;
            radius = 0.0f;
        } else if (kind == EFFECT_PRELIGHT_HGLOW) {
            /* 死ぬ前光/HorizontalGlow: one size-11, .45 s glow. */
            speed = 0.0f;
            life = 0.45f;
            size = 11.0f * 0.30f;
            radius = 0.0f;
        } else if (kind == EFFECT_LONG_ROOT) {
            /* Effect紫長い爆発 root: 20 (authored 20.55), 1-2 s, 3.32-6.89, size 2.6-6.02. */
            speed = (3.32f + effect_random01() * 3.57f) * 0.30f;
            life = 1.0f + effect_random01();
            size = (2.6f + effect_random01() * 3.42f) * 0.30f;
            radius = 0.15f * 0.30f;
            p->rot = effect_random01();
        } else if (kind == EFFECT_LONG_ARCS) {
            speed = (35.0f + effect_random01() * 20.0f) * 0.30f;
            life = 1.0f + effect_random01();
            size = (1.8f + effect_random01() * 1.0f) * 0.30f;
            radius = 0.01f * 0.30f;
        } else if (kind == EFFECT_LONG_SMOKE) {
            speed = (3.0f + effect_random01() * 6.0f) * 0.30f;
            life = 1.0f + effect_random01();
            size = (1.8f + effect_random01() * 1.0f) * 0.30f;
            radius = 0.80f * 0.30f * effect_random01();
        } else if (kind == EFFECT_LONG_FLICKS) {
            speed = (5.6f + effect_random01() * 1.4f) * 0.30f;
            life = 1.0f + effect_random01();
            size = (1.0f + effect_random01() * 0.2f) * 0.30f;
            radius = 0.60f * 0.30f * effect_random01();
        } else if (kind == EFFECT_LONG_GLOW) {
            speed = 0.0f;
            life = 2.0f;
            size = 9.0f * 0.30f;
            radius = 0.10f * 0.30f;
            p->rot = effect_random01();
        } else if (kind == EFFECT_BOSS_DEATH_GLOW) {
            /* 死ぬ大爆発/DeathStandard glow, .8 nested prefab scale. */
            speed = 0.0f;
            life = 1.0f;
            size = 8.0f * 0.80f;
            radius = 0.10f * 0.80f;
            p->rot = effect_random01();
        } else if (kind == EFFECT_BOSS_DEATH_SPARKS) {
            speed = (12.0f + effect_random01() * 18.0f) * 0.80f;
            life = 0.4f + effect_random01() * 0.6f;
            size = (1.2f + effect_random01() * 0.3f) * 0.80f;
            radius = 0.60f * 0.80f;
        } else if (kind == EFFECT_BOSS_DEATH_ARCS) {
            speed = (45.0f + effect_random01() * 15.0f) * 0.80f;
            life = 0.5f + effect_random01() * 0.1f;
            size = (1.8f + effect_random01() * 1.0f) * 0.80f;
            radius = 0.01f * 0.80f;
        } else if (kind == EFFECT_BOSS_DEATH_RADIAL) {
            speed = (12.0f + effect_random01() * 8.0f) * 0.80f;
            life = 0.6f + effect_random01() * 0.4f;
            size = (2.0f + effect_random01() * 0.5f) * 0.80f;
            radius = 1.4f * 0.80f * effect_random01();
        } else if (kind == EFFECT_BOSS_DEATH_CENTRAL) {
            speed = (2.0f + effect_random01() * 6.0f) * 0.80f;
            life = 0.4f + effect_random01() * 0.3f;
            size = (2.2f + effect_random01() * 0.4f) * 0.80f;
            radius = 0.4f * 0.80f * effect_random01();
        } else if (kind == EFFECT_BOSS_DEATH_TRAIL) {
            /* SmokeArcs' birth sub-emitter: 6 puffs, .2-.5 s, size 1-2.5
             * under the .8 nested scale.  Its disabled shape means the
             * sub-emitter starts on the parent arc at the explosion centre. */
            speed = 0.0f;
            life = 0.2f + effect_random01() * 0.3f;
            size = (1.0f + effect_random01() * 1.5f) * 0.80f;
            radius = 0.01f * 0.80f;
        } else {
            /* EnemyBreak root fire: 45 particles, .4-.6 s, speed 8-14,
             * size 1.5-2 under EnemyBreak's .25 scale. */
            speed = (8.0f + effect_random01() * 6.0f) * 0.25f;
            life = 0.4f + effect_random01() * 0.2f;
            size = (1.5f + effect_random01() * 0.5f) * 0.25f;
            radius = 0.25f;
        }
        p->x = x + cosf(a) * radius;
        p->y = y + sinf(a) * radius;
        p->vx = cosf(a) * speed;
        p->vy = sinf(a) * speed;
        if (kind == EFFECT_SMOKE_RADIAL || kind == EFFECT_SMOKE_CENTRAL) {
            /* Both smoke prefabs have an enabled local-space VelocityModule
             * with X/Y = two constants -0.2..0.2, under the .6 root scale. */
            p->vx += (effect_random01() * 0.4f - 0.2f) * 0.60f;
            p->vy += (effect_random01() * 0.4f - 0.2f) * 0.60f;
        }
        if (kind == EFFECT_BOSS_DEATH_TRAIL) {
            /* SmokeTrail keeps the same -0.2..0.2 local-space velocity. */
            p->vx += (effect_random01() * 0.4f - 0.2f) * 0.80f;
            p->vy += (effect_random01() * 0.4f - 0.2f) * 0.80f;
        }
        p->t = 0.0f;
        p->delay = delay;
        p->life = life;
        p->size = size;
        /* All RecoveryEffect/SavePoint RotationModules are disabled; the
         * varied star angles come from the authored row-2 cells, so every
         * particle keeps the serialized rotation of zero. */
        p->rot = 0.0f;
        p->kind = (unsigned char)kind;
        p->active = 1;
    }
}

/* Object.Instantiate(effectPrefab.enemyBreak), including the prefab's own
 * NSoundPlayView("Brake").  Used by State_Enemy7_Break and by each core's
 * authored enemy即BreakFlg release. */
static void enemy_break_burst(float x, float y)
{
    effect_burst(x, y, EFFECT_BREAK);
    effect_burst(x, y, EFFECT_RING);
    effect_burst(x, y, EFFECT_HGLOW);
    audio_play_se("Brake");
}

/* StageWall (enemyID 16) is a five-hit prop.  Its Animator is enabled but has
 * no controller, and stage3_wall_break is one 32x258 sprite, so PC has no
 * wall-frame break animation.  BulletHitEnemyPrecenter releases the view at
 * HP zero and instantiates enemyBreak at the transform (breakEffectPoint is
 * null) with scale 1.  StageWall has no per-hit sound.  State_StageHasira_Wait
 * sets OneDmgFlg, so BulletHitEnemyPrecenter spawns a "1" at the bullet or
 * melee transform plus (0, 0.2) on every hit; damage_number_spawn() adds that
 * 0.2. */
static void stage_wall_hit(Prop *p, float sx, float sy)
{
    damage_number_spawn(sx, sy, 1);
    if (--p->hp > 0) return;
    p->active = 0;
    enemy_break_burst(p->x, p->y);
}

/* Object.Instantiate(effectPrefab.bigBreak): BigDeathEffect contains the
 * DeathStandard glow, Sparks, SmokeRadial and SmokeCentral systems. */
static void enemy_big_break_burst(float x, float y)
{
    effect_burst(x, y, EFFECT_BIG);
    effect_burst(x, y, EFFECT_BIG_SPARKS);
    effect_burst(x, y, EFFECT_SMOKE_RADIAL);
    effect_burst(x, y, EFFECT_SMOKE_CENTRAL);
}

/* Stage1Boss.Boss登場EffectCol instantiates the complete Effect紫爆発 prefab:
 * purple burst, SmokeArcs/SmokeTrail/Smoke, BigGlow and Flicks. */
static void boss1_intro_explosion(float x, float y)
{
    effect_burst(x, y, EFFECT_INTRO);
    effect_burst(x, y, EFFECT_INTRO_ARCS);
    effect_burst(x, y, EFFECT_INTRO_TRAIL);
    effect_burst(x, y, EFFECT_INTRO_SMOKE);
    effect_burst(x, y, EFFECT_INTRO_GLOW);
    effect_burst(x, y, EFFECT_INTRO_FLICKS);
}

/* Stage1Boss's 3.381 s Effect紫長い爆発. */
static void boss1_long_explosion(float x, float y)
{
    effect_burst(x, y, EFFECT_LONG_ROOT);
    effect_burst(x, y, EFFECT_LONG_ARCS);
    effect_burst(x, y, EFFECT_LONG_SMOKE);
    effect_burst(x, y, EFFECT_LONG_GLOW);
    effect_burst(x, y, EFFECT_LONG_FLICKS);
}

/* 死ぬ前光: the 45-particle purple fire plus its Ring and HorizontalGlow. */
static void boss1_prelight_explosion(float x, float y)
{
    effect_burst(x, y, EFFECT_PRELIGHT);
    effect_burst(x, y, EFFECT_PRELIGHT_RING);
    effect_burst(x, y, EFFECT_PRELIGHT_HGLOW);
}

/* 死ぬ大爆発: DeathStandard glow, Sparks, SmokeArcs + its SmokeTrail birth
 * sub-emitter, SmokeRadial and SmokeCentral under the nested .8 scale. */
static void boss1_death_explosion(float x, float y)
{
    effect_burst(x, y, EFFECT_BOSS_DEATH_GLOW);
    effect_burst(x, y, EFFECT_BOSS_DEATH_SPARKS);
    effect_burst(x, y, EFFECT_BOSS_DEATH_ARCS);
    effect_burst(x, y, EFFECT_BOSS_DEATH_TRAIL);
    effect_burst(x, y, EFFECT_BOSS_DEATH_RADIAL);
    effect_burst(x, y, EFFECT_BOSS_DEATH_CENTRAL);
}

static void update_effects(float dt)
{
    for (int i = 0; i < MAX_EFFECT_PARTICLES; i++) {
        EffectParticle *p = &G.effect_particles[i];
        if (!p->active) continue;
        p->t += dt;
        if (p->t < p->delay) continue;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        /* The prefabs carry these non-zero gravity modifiers; Unity's 2D
         * physics gravity is -9.81 on Y, and the effect transform scale does
         * not change acceleration. */
        if (p->kind == EFFECT_BIG_SPARKS ||
            p->kind == EFFECT_BOSS_DEATH_SPARKS)
            p->vy -= 9.81f * 0.5f * dt;
        else if (p->kind == EFFECT_INTRO_ARCS ||
                 p->kind == EFFECT_BOSS_DEATH_ARCS)
            p->vy -= 9.81f * 3.0f * dt;
        else if (p->kind == EFFECT_INTRO || p->kind == EFFECT_INTRO_TRAIL)
            p->vy -= 9.81f * 0.2f * dt;
        else if (p->kind == EFFECT_SMOKE_RADIAL ||
                 p->kind == EFFECT_SMOKE_CENTRAL ||
                 p->kind == EFFECT_BOSS_DEATH_RADIAL ||
                 p->kind == EFFECT_BOSS_DEATH_CENTRAL)
            p->vy += 9.81f * 0.3f * dt;   /* authored gravityModifier -0.3 */
        else if (p->kind == EFFECT_BOSS_DEATH_TRAIL)
            p->vy += 9.81f * 0.2f * dt;   /* authored gravityModifier -0.2 */
        if (p->t >= p->delay + p->life) p->active = 0;
    }
}

static EnemyStat g_stats[64];
static int g_nstats = 0;
#ifdef UDONGE_PREVIEW
#include <stdarg.h>
/* Per-frame attribution for game_perf_sample(): logger flush time in the frame
 * tail and NPC bank uploads.  Both are written on this thread, so a slow frame
 * can be blamed instead of guessed. */
static unsigned int g_frame_flush_us;   /* diag flushes in the frame tail */
static int g_frame_npc_loads;

/* A log line used to cost about 10 ms on the memory card (open + append +
 * close), i.e. more than a gameplay frame, and it fired from inside the frame
 * it was measuring.  While a stage is playing, lines are buffered in RAM and
 * written from main.c's pacing slot (see game_log_service) so the instrument
 * never costs a frame.  Loading screens keep an immediate, flushed write: that
 * is where a crash needs the last line, and no frame pacing depends on it. */
typedef struct {
    const char *path;
    char buf[65536];
    size_t len;
    int dropped;
    FILE *f;
} DiagBuf;
static DiagBuf g_npc_log = { UDONGE_DATA_DIR "/npc.log" };
static DiagBuf g_dbg_log = { UDONGE_DATA_DIR "/dbg.txt" };

/* The handle stays open: on this card the open/close pair, not the bytes, is
 * what costs milliseconds, and a load screen writes a line per texture. */
static FILE *diag_file(DiagBuf *d)
{
    if (!d->f) d->f = fopen(d->path, "a");
    return d->f;
}

/* What a flush costs on this card, learned while running; the pacing-slot guard
 * below uses it so a flush is never started with less slack than it needs.
 * If the card is slower than the clamp a flush may be skipped for a while; the
 * buffers then drop lines (they are debug traces) and the rest is written by
 * game_log_flush() at exit. */
static unsigned int g_flush_cost_us = 10000;

/* At most this much per flush, so one burst cannot turn into the multi-14 ms
 * write that the measured windows showed on this card. */
#define DIAG_FLUSH_MAX (16u * 1024u)

static void diag_flush(DiagBuf *d)
{
    if (!d->len && !d->dropped) return;
    unsigned int t0 = sceKernelGetProcessTimeLow();
    FILE *f = diag_file(d);
    if (f) {
        if (d->len) {
            size_t n = d->len < DIAG_FLUSH_MAX ? d->len : DIAG_FLUSH_MAX;
            fwrite(d->buf, 1, n, f);
            memmove(d->buf, d->buf + n, d->len - n);
            d->len -= n;
        }
        /* Marker last: it counts lines lost since the previous flush, so it
         * belongs after the lines that did make it into this window. */
        if (d->dropped)
            fprintf(f, "[%d lines dropped: buffer full]\n", d->dropped);
        fflush(f);
    }
    /* Cleared even when the file could not be opened, or the buffer would stay
     * full forever and silently drop every later line. */
    if (!f) d->len = 0;
    d->dropped = 0;
    unsigned int cost = sceKernelGetProcessTimeLow() - t0;
    g_frame_flush_us += cost;
    unsigned int avg = (g_flush_cost_us * 3u + cost) / 4u;
    g_flush_cost_us = avg < 8000u ? 8000u : (avg > 20000u ? 20000u : avg);
}

/* Called from main() after the loop, so a run that ends normally still leaves
 * its buffered lines in the log. */
void game_log_flush(void)
{
    /* Flushes are capped at 16 KiB so they fit a pacing slot; at exit, loop
     * until both buffers are empty (the process is going away). */
    while (g_npc_log.len) diag_flush(&g_npc_log);
    while (g_dbg_log.len) diag_flush(&g_dbg_log);
    diag_flush(&g_npc_log);
    diag_flush(&g_dbg_log);
}

/* Called from main() inside the 60 Hz pacing slot, i.e. while the frame is
 * waiting for the next vblank anyway.  A memory-card write costs several
 * milliseconds, so doing it here costs no frame; the flush time is still
 * accounted in g_frame_flush_us for the diagnostics. */
void game_log_service(int idle_us)
{
    /* Only start a flush when the frame has more slack left than the card has
     * been measured to need, plus 1 ms of margin, and never flush both files in
     * the same frame.  In a heavy scene the lines wait and the buffer drops them
     * instead of costing a frame. */
    if (idle_us <= (int)g_flush_cost_us + 1000) return;
    /* Alternate which file goes first so npc.log traffic cannot starve dbg.txt. */
    static int turn = 0;
    DiagBuf *first = turn ? &g_dbg_log : &g_npc_log;
    DiagBuf *second = turn ? &g_npc_log : &g_dbg_log;
    turn ^= 1;
    if (first->len || first->dropped) diag_flush(first);
    else if (second->len || second->dropped) diag_flush(second);
}

static int diag_buffered(void)
{
    return G.state == ST_PLAY && G.loaded;
}

static void diag_write(DiagBuf *d, const char *fmt, va_list ap)
{
    char line[512];
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    if (n < 0) return;
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    if (!diag_buffered()) {
        /* Load screens and teardown: write immediately so a crash keeps the
         * last line.  Not counted as frame cost - no frame is being measured. */
        diag_flush(d);               /* keep the file in order */
        FILE *f = diag_file(d);
        if (f) {
            fwrite(line, 1, (size_t)n, f);
            fputc('\n', f);
            fflush(f);
        }
        return;
    }
    /* Never do file I/O from inside a measured frame: a full buffer drops the
     * line (they are debug traces) and the next flush says how many. */
    if (d->len + (size_t)n + 1 > sizeof(d->buf)) {
        d->dropped++;
        return;
    }
    memcpy(d->buf + d->len, line, (size_t)n);
    d->len += (size_t)n;
    d->buf[d->len++] = '\n';
}

static void dbg_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag_write(&g_dbg_log, fmt, ap);
    va_end(ap);
}
#else
#define dbg_log(...) ((void)0)
#endif

static int g_player_hp = 100, g_melee_dmg = 15, g_bullet_dmg = 10, g_down_count = 5;
static Stage g_actors;
static int g_actors_loaded = 0;
static int g_actors_trimmed = 0;
/* Game-over Continue releases the actor banks before the stage decode so the
 * 16 MiB stage sheet has a free block, then asks load_stage() to restore them
 * before its warm-up draw. */
static int g_reload_actors_after_load = 0;
/* Pause-menu Restart can keep the current stage's decoded pack and textures;
 * only the runtime state and native NPC banks need rebuilding. */
static int g_reuse_stage_on_load = 0;
/* Stage NPCs are loaded from the native-resolution gallery banks (e1..e9),
 * one pack per enemy id.  The gameplay actor bank is globally downscaled to
 * fit Vita texture memory, which made enlarged enemies visibly soft; these
 * per-id banks keep every authored NPC pixel. */
static Stage g_npc[MAX_NPC_PACKS];
static int g_npc_loaded[MAX_NPC_PACKS];
static int g_npc_id[MAX_NPC_PACKS];
/* Stage 3's scripted fake Boss 3 uses only the four clips its gimmick probes;
 * this keeps the 15.6 MiB full Boss 3 bank off the corridor's memory budget. */
static Stage g_fake_boss;
static int g_fake_boss_loaded;
/* Native red-slime projectile frames (e9_ball.udp).  The resident
 * actor bank resamples Slime_red_ball to 44x43, and its 1.6x1.55 world frame
 * is drawn about 102 px wide, so the Stage-2 shot was a 2.3x upscale of a
 * thumbnail.  e9_ball keeps the authored 160x155 frame at 160 px, which is
 * already ~1:1 at that size and costs about 1.6 MiB. */
static Stage g_ball9;
static int g_ball9_loaded;
/* Native Stage-2 shots (stage2_shot.udp).  The actor bank stores
 * WhiteMonBullet at 89x37 and spider_ito2 at 37x33; the pack keeps the
 * authored pixels, cropped around the PC canvas centre.  Loaded only when a
 * WhiteMon or spider is in the stage, so Stage 1 does not pay the ~4.1 MiB. */
static Stage g_shot2;
static int g_shot2_loaded;
/* A missing/corrupt gallery pack must not be re-decoded every frame: e1 is
 * 53 native frames, so a failed open used to stall the renderer repeatedly. */
static float g_npc_fail_until[42];
static int g_ui_assets_loaded = 0;
static int g_boot_loading_done = 0;
/* Native-resolution player bank (the same pl.udp used by the gallery).  The
 * gameplay pack stores the player at a reduced texture size; drawing from
 * that made Udonge half the PC sprite-rect size.  Keep one native copy for
 * the in-game player and keep the reduced bank as a fallback. */
static Stage g_player_anim;
static int g_player_anim_loaded = 0;
/* Native-resolution clip bank used only by the gallery's full-size views.
 * Only one gallery entry is resident at a time. */
static Stage g_gallery_actors;
static int g_gallery_actors_loaded = 0;
static char g_gallery_pack_name[8];

static const char *STAGE_IDS[6] = {"stage1", "stage2", "stage3", "boss1", "boss2", "boss3"};
static const char *STAGE_NAMES[6] = {
    "1  CAVE DEPTHS", "2  TENTACLE GROVE", "3  SPIDER NEST",
    "B1  BOSS: TENTACLE", "B2  BOSS: SPIDER", "B3  BOSS: UDONGE"
};

/* AudioClip names from the game's DLC bundle, in stage order. */
static const char *STAGE_BGM[6] = {
    "Stage_1", "Stage_1", "Stage_1", "BossBtl", "BossBtl", "BossBtl"
};

static const char *stage_file(int i)
{
    static char buf[128];
    snprintf(buf, sizeof(buf), "%s/stages/%s.udp", UDONGE_DATA_DIR, STAGE_IDS[i]);
    return buf;
}

static void pack_set_pixel_perfect(Stage *st)
{
    /* SpriteRenderer pixels must stay square and hard-edged.  Bilinear
     * sampling on the native actor bank produced the soft/muddy enemies;
     * nearest keeps the exact PC texels at every PPU scale. */
    for (int i = 0; i < st->ntex; i++) {
        if (!st->tex[i].tex) continue;
        glBindTexture(GL_TEXTURE_2D, st->tex[i].tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
}

static void load_actor_pack(void)
{
    if (g_actors_loaded) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/actors.udp", UDONGE_DATA_DIR);
    g_actors_loaded = pack_load(&g_actors, path);
    if (g_actors_loaded) pack_set_pixel_perfect(&g_actors);
    snprintf(path, sizeof(path), "%s/gallery/pl.udp", UDONGE_DATA_DIR);
    g_player_anim_loaded = pack_load(&g_player_anim, path);
    if (g_player_anim_loaded) {
        pack_set_pixel_perfect(&g_player_anim);
        /* pl.udp is the gallery master and carries every H drawing.  In-stage
         * play only needs the normal movement/combat clips; releasing the H
         * textures frees ~11 MB, which is what lets the native e1 tentacle
         * bank stay resident alongside the 68 MB stage. */
        pack_release_clip_textures(&g_player_anim, "pl/H_", "pl/red_H");
        /* H_saimin is the in-game hypnosis Stand animation, not a capture CG.
         * It is tiny (eight 107x152 frames) and must stay resident or the
         * player falls back to the compact stand art, which is larger and
         * static while SaiminFlame is counting. */
        pack_reload_clip_textures(&g_player_anim, "pl/H_saimin", NULL);
        /* draw_red_h() needs the remaining H clips, so start_h(8) re-uploads
         * them once the stage has released the pool and
         * release_red_h_player_art() gives them back when the scene ends. */
    }
}

static float sx_of(float wx);
static float sy_of(float wy);
static unsigned char hud_group_a(unsigned char a);

/* Preview-build instrumentation only: records real pool headroom and the
 * result of each native NPC bank load so memory policy is decided from
 * hardware numbers instead of estimates. */
#ifdef UDONGE_PREVIEW
#include <stdarg.h>
static void npc_diag(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    diag_write(&g_npc_log, fmt, ap);
    va_end(ap);
}
static void npc_diag_mem(const char *tag)
{
    npc_diag("%s: VRAM=%.2f RAM=%.2f PHY=%.2f BUDGET=%.2f EXT=%.2f MiB", tag,
             (double)vglMemFree(VGL_MEM_VRAM) / 1048576.0,
             (double)vglMemFree(VGL_MEM_RAM) / 1048576.0,
             (double)vglMemFree(VGL_MEM_PHYCONT) / 1048576.0,
             (double)vglMemFree(VGL_MEM_BUDGET) / 1048576.0,
             (double)vglMemFree(VGL_MEM_EXTERNAL) / 1048576.0);
}
#else
#define npc_diag(...) ((void)0)
#define npc_diag_mem(...) ((void)0)
void game_log_flush(void) {}
void game_log_service(int idle_us) { (void)idle_us; }
#endif

#if UDONGE_PREVIEW == 53
/* Preview 53's one-shot clamp self-check, run once on the first play frame.
 * build/check_cam_clamp_run.py replays the logged cases through the
 * decompiled PC component. */
static void preview_cam_selfcheck(void)
{
    static int checked;
    if (checked) return;
    checked = 1;
    /* Four groups, all logged for build/check_cam_clamp_run.py:
     *   40 near-face states (0.3..1.0 outside a face, moving into it),
     *   6 diagonal cases that clamp both axes in one frame,
     *   24 face cases (each box side, delta 0 on the blocked axis so the
     *      library's forced 0.1 nudge runs),
     *   a 120-frame walk whose corner flags carry across frames (it opens
     *      with a two-frame prologue that only a warm state resolves like
     *      the PC - see the sequence in check_cam_clamp_run.py). */
    {
        unsigned int s = 12345u;
        memset(G.cam_hchk, 0, sizeof(G.cam_hchk));
        memset(G.cam_vchk, 0, sizeof(G.cam_vchk));
        /* 40 states seeded 0.1..0.5 units outside one box face and moving
         * 0.4..1.0 into it, so nearly all of them actually clamp. */
        for (int i = 0; i < 40; i++) {
            s = s * 1103515245u + 12345u;
            const float *box = STAGE2_CAM_BOXES[s % 6u];
            s = s * 1103515245u + 12345u;
            int side = (int)(s % 4u);
            s = s * 1103515245u + 12345u;
            float off = 0.10f + (float)(s % 41u) * 0.01f;
            s = s * 1103515245u + 12345u;
            float mag = 0.40f + (float)(s % 61u) * 0.01f;
            float cx, cy, dx, dy;
            if (side < 2) {
                cx = (side == 0 ? box[0] - off - 4.8f
                                : box[2] + off + 4.8f);
                cy = (box[1] + box[3]) * 0.5f;
                dx = (side == 0 ? mag : -mag);
                dy = 0.0f;
            } else {
                cy = (side == 2 ? box[1] - off - 2.7f
                                : box[3] + off + 2.7f);
                cx = (box[0] + box[2]) * 0.5f;
                dx = 0.0f;
                dy = (side == 2 ? mag : -mag);
            }
            memset(G.cam_hchk, 0, sizeof(G.cam_hchk));
            memset(G.cam_vchk, 0, sizeof(G.cam_vchk));
            geom_camera_clamp(&dx, &dy, cx, cy);
            npc_diag("camcheck %d %.6f %.6f %.6f %.6f %.6f %.6f", i,
                     (double)cx, (double)cy, (double)dx, (double)dy,
                     (double)(cx + dx), (double)(cy + dy));
        }
        /* Six diagonal cases that clamp both axes in one frame (found by a
         * search over the model, then verified here). */
        static const float both[6][4] = {
            { 85.045f,   1.226f,  0.584f,  0.381f },
            { -17.528f,  1.454f, -0.511f,  0.526f },
            { 56.910f, -12.396f,  0.359f, -0.556f },
            { 57.046f, -12.396f,  0.440f, -0.453f },
            { -17.528f,  1.089f, -0.491f,  0.490f },
            { -17.478f, -1.615f, -0.189f, -0.409f },
        };
        for (int i = 0; i < 6; i++) {
            float cx = both[i][0], cy = both[i][1];
            float dx = both[i][2], dy = both[i][3];
            memset(G.cam_hchk, 0, sizeof(G.cam_hchk));
            memset(G.cam_vchk, 0, sizeof(G.cam_vchk));
            geom_camera_clamp(&dx, &dy, cx, cy);
            npc_diag("camcheck %d %.6f %.6f %.6f %.6f %.6f %.6f", 40 + i,
                     (double)cx, (double)cy, (double)dx, (double)dy,
                     (double)(cx + dx), (double)(cy + dy));
        }
        for (int b = 0; b < STAGE2_CAM_BOX_COUNT; b++) {
            const float *box = STAGE2_CAM_BOXES[b];
            float mx_ = (box[0] + box[2]) * 0.5f;
            float my_ = (box[1] + box[3]) * 0.5f;
            for (int side = 0; side < 4; side++) {
                int horiz = side < 2;
                float face = horiz ? (side == 0 ? box[0] : box[2])
                                   : (side == 0 ? box[1] : box[3]);
                float cx = horiz ? face + (side == 0 ? 4.85f : -4.85f) : mx_;
                float cy = horiz ? my_
                                 : face + (side == 0 ? 2.75f : -2.75f);
                float dx = horiz ? 0.0f : 0.3f;
                float dy = horiz ? 0.3f : 0.0f;
                memset(G.cam_hchk, 0, sizeof(G.cam_hchk));
                memset(G.cam_vchk, 0, sizeof(G.cam_vchk));
                geom_camera_clamp(&dx, &dy, cx, cy);
                                    npc_diag("camcheck %d %.6f %.6f %.6f %.6f %.6f %.6f",
                             46 + b * 4 + side, (double)cx, (double)cy,
                         (double)dx, (double)dy, (double)(cx + dx),
                         (double)(cy + dy));
            }
        }
        /* Persistence prologue: a two-frame move from (57.068, -6.189) whose
         * second frame only resolves like the PC when the corner flag set by
         * the first frame is still there (0.469 vs a clamped -0.128). */
        float sx = 57.068f, sy = -6.189f;
        memset(G.cam_hchk, 0, sizeof(G.cam_hchk));
        memset(G.cam_vchk, 0, sizeof(G.cam_vchk));
        for (int f = 0; f < 120; f++) {
            float dx, dy;
            if (f == 0) {
                dx = -0.068f;
                dy = -0.409f;
            } else if (f == 1) {
                dx = 0.469f;
                dy = 0.373f;
            } else {
                int k = f - 2;
                dx = (k % 24 < 12) ? 0.12f : -0.12f;
                dy = (k % 30 < 15) ? 0.0f : 0.06f;
            }
            float cx = sx, cy = sy;
            geom_camera_clamp(&dx, &dy, cx, cy);
            sx = cx + dx;
            sy = cy + dy;
            npc_diag("camseq %d %.6f %.6f %.6f %.6f %.6f %.6f", f,
                     (double)cx, (double)cy, (double)dx, (double)dy,
                     (double)sx, (double)sy);
        }
        /* The probe must not leave its flags behind for gameplay. */
        memset(G.cam_hchk, 0, sizeof(G.cam_hchk));
        memset(G.cam_vchk, 0, sizeof(G.cam_vchk));
    }
}
#endif

/* Hardware frame-time capture (preview builds only).  main.c hands over the
 * time a frame spent in update+draw and the real interval between frames;
 * every 150 frames (2.5 s) the distribution is appended to npc.log, so the
 * shooting / enemy-heavy stutter can be measured on the console instead of
 * inferred from the code. */
#ifdef UDONGE_PREVIEW
/* SE counters are window deltas, but the window must start at gameplay, not at
 * app start: the load screen decodes the whole SE set, and charging that to the
 * first gameplay frame made the tool report a 2.2 s decode on an 8 ms frame. */
#define PERF_WINDOW 150   /* 2.5 s at 60 fps */
static int g_perf_se_calls, g_perf_se_decodes;
static double g_perf_se_ms;

/* The load iteration itself is not a gameplay frame: it now also runs the
 * warm-up play draw, so its work sample must not enter the gameplay window. */
static int g_perf_skip_next;

static void game_perf_rebase(void)
{
    int calls = 0, decodes = 0;
    g_perf_skip_next = 1;
    double ms = 0.0;
    audio_se_stats(&calls, &decodes, &ms);
    g_perf_se_calls = calls;
    g_perf_se_decodes = decodes;
    g_perf_se_ms = ms;
    /* The load screen's own bank uploads and flushes must not be charged to the
     * first gameplay frame either. */
    g_frame_npc_loads = 0;
    g_frame_flush_us = 0;
}

/* Insertion sort for the 150-sample window: n is tiny and the data is nearly
 * ordered, so this beats calling qsort twice per report. */
static void perf_sort(float *v)
{
    for (int i = 1; i < PERF_WINDOW; i++) {
        float a = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > a) { v[j + 1] = v[j]; j--; }
        v[j + 1] = a;
    }
}
#endif

void game_perf_sample(float work_ms, float frame_ms)
{
#ifdef UDONGE_PREVIEW
    static float work[PERF_WINDOW], frame[PERF_WINDOW];
    static int n, reports, slow_logged;
    if (g_perf_skip_next) {
        g_perf_skip_next = 0;
        return;
    }
    static float flush_max;
    static int flush_n;
    /* Attribute this frame: SE WAV decodes and NPC bank uploads are the two
     * candidates for a multi-millisecond gameplay frame.  Logger time is not a
     * gameplay cost any more - flushes happen in the pacing slot, after this
     * sample - so it is reported separately as flush=NxMS. */
    double flush_ms = (double)g_frame_flush_us / 1000.0;
    if (flush_ms > 0.05) {
        flush_n++;
        if ((float)flush_ms > flush_max) flush_max = (float)flush_ms;
    }
    int se_calls = 0, se_decodes = 0;
    double se_ms = 0.0;
    audio_se_stats(&se_calls, &se_decodes, &se_ms);
    if (work_ms >= 8.0f && !slow_logged) {
        slow_logged = 1;
        npc_diag("slow: work=%.2f se_calls=%d se_new=%d se_ms=%.2f npc_loads=%d",
                 (double)work_ms, se_calls - g_perf_se_calls,
                 se_decodes - g_perf_se_decodes, se_ms - g_perf_se_ms,
                 g_frame_npc_loads);
    }
    g_perf_se_calls = se_calls;
    g_perf_se_decodes = se_decodes;
    g_perf_se_ms = se_ms;
    g_frame_flush_us = 0;
    g_frame_npc_loads = 0;
    work[n] = work_ms;
    frame[n] = frame_ms;
    n++;
    if (n < PERF_WINDOW) return;
    float ws[PERF_WINDOW], fs[PERF_WINDOW];
    for (int i = 0; i < PERF_WINDOW; i++) { ws[i] = work[i]; fs[i] = frame[i]; }
    perf_sort(ws);
    perf_sort(fs);
    int over17 = 0, over20 = 0, over33 = 0;
    float wsum = 0.0f, fsum = 0.0f;
    for (int i = 0; i < PERF_WINDOW; i++) {
        wsum += work[i];
        fsum += frame[i];
        if (frame[i] > 17.0f) over17++;
        if (frame[i] > 20.0f) over20++;
        if (frame[i] > 33.0f) over33++;
    }
    npc_diag("perf %d: work avg=%.2f p50=%.2f p95=%.2f max=%.2f | frame avg=%.2f "
             "p50=%.2f p95=%.2f max=%.2f | >17ms=%d >20ms=%d >33ms=%d | "
             "flush=%dx%.2f",
             ++reports, (double)(wsum / (float)PERF_WINDOW),
             (double)ws[PERF_WINDOW / 2 - 1], (double)ws[PERF_WINDOW * 95 / 100],
             (double)ws[PERF_WINDOW - 1],
             (double)(fsum / (float)PERF_WINDOW),
             (double)fs[PERF_WINDOW / 2 - 1], (double)fs[PERF_WINDOW * 95 / 100],
             (double)fs[PERF_WINDOW - 1], over17, over20, over33,
             flush_n, (double)flush_max);
    n = 0;
    slow_logged = 0;
    flush_max = 0.0f;
    flush_n = 0;

#else
    (void)work_ms;
    (void)frame_ms;
#endif
}

static void free_stage_npcs(void)
{
    if (g_ball9_loaded) {
        pack_free(&g_ball9);
        g_ball9_loaded = 0;
    }
    if (g_shot2_loaded) {
        pack_free(&g_shot2);
        g_shot2_loaded = 0;
    }
    if (g_fake_boss_loaded) {
        pack_free(&g_fake_boss);
        g_fake_boss_loaded = 0;
    }
    for (int i = 0; i < 42; i++) g_npc_fail_until[i] = 0.0f;
    for (int i = 0; i < MAX_NPC_PACKS; i++) {
        if (g_npc_loaded[i]) {
            pack_free(&g_npc[i]);
            g_npc_loaded[i] = 0;
        }
        g_npc_id[i] = -1;
    }
}

/* The stage keeps about 50 MB of terrain and NPC textures resident.  GameOver
 * and the loss-scene gallery need their own animated CG cache, so keeping the
 * stage alive exhausted the Vita texture pool: frame uploads started to fail
 * and draw_gameover() fell back to the static ui/go_N.png, which is what made
 * the sequence look frozen and different from the gallery. */
static void release_stage_art(void)
{
    free_stage_npcs();
    if (G.loaded) {
        pack_free(&G.stage);
        G.loaded = 0;
    }
    G.nenemies = 0;
    G.nprops = 0;
    G.nbullets = 0;
}

static int stage_npc_want(int id)
{
    /* e6 shares the same 245x276 leech sheet as e5. */
    return id == 6 ? 5 : id;
}

static int stage_npc_has_bank(int want)
{
    /* There is no gallery/e15.udp: the spider web's native drawing lives in
     * actors.udp (kept at its authored size there). */
    return ((want >= 1 && want <= 14) || want == 41) && want != 15;
}

static int stage_npc_near(int id)
{
    int want = stage_npc_want(id);
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->dead && e->death_t <= 0.0f) continue;
        if (!e->active) continue;
        if (stage_npc_want(e->id) != want) continue;
        if (fabsf(e->x - G.px) <= 18.0f && fabsf(e->y - G.py) <= 14.0f) return 1;
    }
    return 0;
}

static int player_frame(const char *clip, float t, int *tex, float *w, float *h,
                        Stage **owner)
{
    /* The full gallery player pack is trimmed after load to free VRAM for the
     * native NPC banks.  A clip that is still present but whose textures were
     * released must fall through to the compact actor sheet (this is how the
     * red-slime H scene keeps drawing instead of sampling texture 0). */
    Stage *banks[2];
    int nbank = 0;
    if (g_player_anim_loaded) banks[nbank++] = &g_player_anim;
    if (g_actors_loaded) banks[nbank++] = &g_actors;
    for (int b = 0; b < nbank; b++) {
        Stage *st = banks[b];
        int first = 0, count = 0, loop = 1;
        float fps = 12.0f;
        if (!pack_anim(st, clip, &first, &count, &fps, &loop) || count <= 0)
            continue;
        int idx = (int)(t * fps);
        if (idx < 0) idx = 0;
        idx = loop ? (idx % count) : (idx < count ? idx : count - 1);
        if (!pack_aframe(st, first + idx, tex, w, h)) continue;
        if (*tex >= 0 && *tex < st->ntex && st->tex[*tex].tex) {
            if (owner) *owner = st;
            return 1;
        }
    }
    return 0;
}

/* pack_anim() is a linear strcmp scan of the pack's clip table (137 entries in
 * the shared actor bank), and every enemy asks for its clip two or three times
 * per frame.  A room with fifty monsters therefore ran tens of thousands of
 * string compares per frame before drawing anything.  Clip names are string
 * literals, so the pointer plus the pack identity is a stable key.  A freed
 * and reloaded pack resets data/nclips (pack_free/pack_load memset it), so a
 * stale entry can never match; pack_aframe() still bounds-checks the result. */
#define CLIP_LOOKUPS 8

typedef struct {
    const Stage *st;
    const void *data;
    const char *clip;
    int first, count, loop;
    float fps;
} ClipLookup;

static ClipLookup g_clip_lookup[CLIP_LOOKUPS];

/* Entries are keyed on the pack's data pointer, but pack_free() + pack_load()
 * hand a same-size buffer back at the same address: after a stage change a
 * clip that exists in both packs would return the previous pack's frames.
 * Every pack reload drops the whole cache. */
static void clip_lookup_clear(void)
{
    memset(g_clip_lookup, 0, sizeof(g_clip_lookup));
}

static int actor_frame_in(Stage *st, const char *clip, float t,
                          int *tex, float *w, float *h)
{
    if (!st || !clip) return 0;
    unsigned int hsh = ((unsigned int)((uintptr_t)clip >> 4) * 2654435761u) ^
                       (unsigned int)((uintptr_t)st >> 7);
    ClipLookup *lk = &g_clip_lookup[hsh & (CLIP_LOOKUPS - 1)];
    int first, count, loop;
    float fps;
    if (lk->st == st && lk->data == (const void *)st->data && lk->clip == clip) {
        first = lk->first; count = lk->count; fps = lk->fps; loop = lk->loop;
    } else {
        first = 0; count = 0; loop = 1; fps = 12.0f;
        int ok = pack_anim(st, clip, &first, &count, &fps, &loop);
        lk->st = st;
        lk->data = (const void *)st->data;
        lk->clip = clip;
        lk->first = first;
        lk->count = ok ? count : 0;
        lk->fps = fps;
        lk->loop = loop;
        if (!ok) return 0;
    }
    if (count <= 0) return 0;
    int idx = (int)(t * fps);
    if (idx < 0) idx = 0;
    idx = loop ? (idx % count) : (idx < count ? idx : count - 1);
    return pack_aframe(st, first + idx, tex, w, h);
}

static int actor_frame(const char *clip, float t, int *tex, float *w, float *h)
{
    if (!g_actors_loaded) return 0;
    return actor_frame_in(&g_actors, clip, t, tex, w, h);
}

/* Native Stage-2 red-ball bank.  Loaded with the other Stage-2 NPC banks so
 * the first shot never opens a pack inside a frame. */
static int ensure_ball9_pack(void)
{
    if (g_ball9_loaded) return 1;
    char path[256];
    snprintf(path, sizeof(path), "%s/e9_ball.udp", UDONGE_DATA_DIR);
    g_ball9_loaded = pack_load(&g_ball9, path);
    npc_diag("ball9 pack loaded=%d ntex=%d", g_ball9_loaded,
             g_ball9_loaded ? g_ball9.ntex : 0);
    return g_ball9_loaded;
}

static int ensure_shot2_pack(void)
{
    if (g_shot2_loaded) return 1;
    char path[256];
    snprintf(path, sizeof(path), "%s/stage2_shot.udp", UDONGE_DATA_DIR);
    g_shot2_loaded = pack_load(&g_shot2, path);
    npc_diag("stage2 shot pack loaded=%d ntex=%d", g_shot2_loaded,
             g_shot2_loaded ? g_shot2.ntex : 0);
    return g_shot2_loaded;
}

static Stage *enemy_pack(Enemy *e)
{
    int want = stage_npc_want(e->id);
    for (int i = 0; i < MAX_NPC_PACKS; i++) {
        if (g_npc_loaded[i] && g_npc_id[i] == want)
            return &g_npc[i];
    }
    return &g_actors;
}

/* Returns 2 when a bank was newly loaded, 1 when it was already resident,
 * and 0 when it is unavailable.  preload_stage_npcs() counts only the 2s, so
 * the preload total names unique banks rather than one per enemy request. */
static int ensure_npc_pack(int want)
{
    if (!stage_npc_has_bank(want)) return 0;
    if (G.time < g_npc_fail_until[want]) return 0;
    for (int i = 0; i < MAX_NPC_PACKS; i++) {
        if (g_npc_loaded[i] && g_npc_id[i] == want) return 1;
    }
    int slot = -1;
    for (int i = 0; i < MAX_NPC_PACKS; i++) {
        if (!g_npc_loaded[i]) { slot = i; break; }
    }
    if (slot < 0) {
        for (int i = 0; i < MAX_NPC_PACKS; i++) {
            if (!stage_npc_near(g_npc_id[i])) { slot = i; break; }
        }
    }
    if (slot < 0) return 0;
    /* The slot's Stage keeps its address and the recycled pack usually lands
     * on the same data pointer, so cached clip lookups from the old bank must
     * go or the new enemy animates with the old bank's frames. */
    if (g_npc_loaded[slot]) { pack_free(&g_npc[slot]); g_npc_loaded[slot] = 0; }
    clip_lookup_clear();
    char path[256];
    /* e12 and e13 load a stage-only bank written by tools/udonge_pack.py.
     * Enemy 12's death pose lives in e12_stage.udp because gallery/e12.udp is
     * owner-protected gallery art whose MON7 motion list never plays the
     * corpse.  Stage 3 cannot hold the full 20.6 MiB e13 gallery bank beside
     * its 88 MiB stage either; e13_stage.udp is the lean native movement bank
     * with the first 32 authored 242x152 frames (Wait/Dash/Jump/Fall/Down). */
    if (want == 12 || want == 13)
        snprintf(path, sizeof(path), "%s/e%d_stage.udp", UDONGE_DATA_DIR, want);
    else
        snprintf(path, sizeof(path), "%s/gallery/e%d.udp", UDONGE_DATA_DIR, want);
    unsigned long long need = pack_texture_bytes_file(path);
    size_t free_vram = vglMemFree(VGL_MEM_VRAM) + vglMemFree(VGL_MEM_RAM);
    npc_diag("bank e%d: need=%.2f MiB free_sum=%.2f MiB", want,
             (double)need / 1048576.0, (double)free_vram / 1048576.0);
    /* Do not reject a bank from vglMemFree(): vitaGL returns trimmed and
     * deleted textures to reusable blocks without adding them back to that
     * counter, so the old estimate refused banks that actually fit and left
     * every monster on the soft actor sheet.  upload_texture() reports a real
     * out-of-memory glTexImage2D, so pack_load is the authority. */
    (void)need;
    (void)free_vram;
    g_npc_loaded[slot] = pack_load(&g_npc[slot], path);
    g_npc_id[slot] = want;
#ifdef UDONGE_PREVIEW
                if (g_npc_loaded[slot]) g_frame_npc_loads++;
#endif
    /* Boss 2's stage-only bank is normally present.  If a data copy predates
     * e12_stage.udp, use the native gallery e12 bank instead of falling all
     * the way back to the downscaled actors.udp sheet.  The gallery bank has
     * every boss animation except the authored down pose. */
    if (!g_npc_loaded[slot] && want == 12) {
        snprintf(path, sizeof(path), "%s/gallery/e12.udp", UDONGE_DATA_DIR);
        g_npc_loaded[slot] = pack_load(&g_npc[slot], path);
        npc_diag("bank e12: gallery fallback loaded=%d", g_npc_loaded[slot]);
    }
    dbg_log("npc %d prefetch loaded=%d ntex=%d", want, g_npc_loaded[slot],
            g_npc_loaded[slot] ? g_npc[slot].ntex : 0);
    if (!g_npc_loaded[slot]) {
        g_npc_id[slot] = -1;
        g_npc_fail_until[want] = G.time + 2.0f;
        npc_diag("bank e%d: LOAD FAILED", want);
        return 0;
    }
    npc_diag("bank e%d: loaded", want);
    npc_diag_mem("after bank");
    pack_set_pixel_perfect(&g_npc[slot]);
    return 2;
}

static int ensure_fake_boss_pack(void)
{
    if (g_fake_boss_loaded) return 1;
    char path[256];
    snprintf(path, sizeof(path), "%s/e14_stage.udp", UDONGE_DATA_DIR);
    g_fake_boss_loaded = pack_load(&g_fake_boss, path);
    npc_diag("fake boss e14_stage loaded=%d ntex=%d", g_fake_boss_loaded,
             g_fake_boss_loaded ? g_fake_boss.ntex : 0);
    if (g_fake_boss_loaded) {
        pack_set_pixel_perfect(&g_fake_boss);
        npc_diag_mem("after fake boss bank");
    }
    return g_fake_boss_loaded;
}

/* Every native bank a stage can draw is loaded once, before play starts.
 * The old per-frame prefetch opened packs while the player was moving, which
 * is what produced the periodic hitch, and it could only keep a few banks
 * resident; all of Stage 1's banks now fit together. */
static void preload_stage_npcs(void)
{
    int n = 0;
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->dead) continue;
        int want = stage_npc_want(e->id);
        if (!stage_npc_has_bank(want)) continue;
        if (ensure_npc_pack(want) == 2) n++;
    }
    /* Stage 3's fake-Udonge points are prop type 5, not enemy spawns; they
     * become e13 only when the player reaches them.  Load the lean native
     * bank (Wait/Dash/Jump/Fall/Down only, 4.5 MiB) now, after the stage
     * upload and outside the movement loop. */
    for (int i = 0; i < G.nprops; i++) {
        if (G.props[i].type != 5) continue;
        if (ensure_npc_pack(13) == 2) n++;
        break;
    }
    /* Stage 3's Stage3BossGimmick is a scripted set piece, not an Enemy, so
     * its dedicated lean e14 bank is preloaded here rather than through the
     * enemy spawn pass. */
    for (int i = 0; i < G.nprops; i++) {
        if (G.props[i].type != 9) continue;
        if (ensure_fake_boss_pack()) n++;
        break;
    }
    /* Boss 1 creates its two e41 arms at runtime through spawn_enemy_at(). */
    if (G.stage_index == 3) {
        if (ensure_npc_pack(41) == 2) n++;
    }
    for (int i = 0; i < G.nenemies; i++) {
        if (!G.enemies[i].dead && G.enemies[i].id == 9) {
            if (ensure_ball9_pack()) n++;
            break;
        }
    }
    for (int i = 0; i < G.nenemies; i++) {
        if (!G.enemies[i].dead &&
            (G.enemies[i].id == 10 || G.enemies[i].id == 11 ||
             G.enemies[i].id == 12)) {
            if (ensure_shot2_pack()) n++;
            break;
        }
    }
    npc_diag("preload: %d banks, free_sum=%.2f MiB", n,
             (double)(vglMemFree(VGL_MEM_VRAM) + vglMemFree(VGL_MEM_RAM)) /
             1048576.0);
}

static int enemy_frame(Enemy *e, const char *clip, float t,
                       int *tex, float *w, float *h)
{
    Stage *st = enemy_pack(e);
    if (!actor_frame_in(st, clip, t, tex, w, h)) return 0;
    /* A trimmed/absent native bank can still name the clip; never return a
     * frame whose texture was freed, or the quad samples texture 0. */
    return st && *tex >= 0 && *tex < st->ntex && st->tex[*tex].tex != 0;
}

/* Shared canvas dimensions of a clip.  Every packed frame in one clip uses
 * the same canvas, so the gallery can pick one scale for the whole animation;
 * per-frame trimmed bounds made drawings zoom in and out while they played. */
static void actor_clip_canvas(const char *clip, float *max_w, float *max_h)
{
    *max_w = 1.0f;
    *max_h = 1.0f;
    if (!g_actors_loaded) return;
    int first = 0, count = 0, loop = 1;
    float fps = 12.0f;
    if (!pack_anim(&g_actors, clip, &first, &count, &fps, &loop)) return;
    int tex = -1;
    float w = 0, h = 0;
    if (!pack_aframe(&g_actors, first, &tex, &w, &h)) return;
    if (tex >= 0 && tex < g_actors.ntex) {
        *max_w = (float)g_actors.tex[tex].w;
        *max_h = (float)g_actors.tex[tex].h;
    }
}

/* Gallery browsers always loop, even for one-shot clips that must hold their
 * final pose during gameplay. */
static int actor_frame_gallery(const char *clip, float t, int *tex,
                               float *w, float *h)
{
    if (!g_actors_loaded) return 0;
    int first = 0, count = 0, loop = 1;
    float fps = 12.0f;
    if (!pack_anim(&g_actors, clip, &first, &count, &fps, &loop)) return 0;
    float dur = count / fps;
    if (dur > 0.001f) {
        t = fmodf(t, dur);
        if (t < 0.0f) t += dur;
    }
    int idx = (int)(t * fps);
    if (idx < 0) idx = 0;
    if (idx >= count) idx = count - 1;
    return pack_aframe(&g_actors, first + idx, tex, w, h);
}

/* Full-view art box.  The labels start at y=470, so a 464 px box leaves the
 * drawings at their largest integer scale without touching the text. */
#define GALLERY_ART_H 464.0f
/* Top of the first Select Motion button; the title is centred in the band
 * from the screen top to this edge. */
#define GALLERY_MOTION_TOP 52.1f
#define GALLERY_ROW_H 36.32f
#define GALLERY_ROW_GAP 11.5f
/* Eight rows plus Play All fit between the title band and the frame's lower
 * rail.  The fake-Udonge list has thirteen rows and scrolls through them. */
#define GALLERY_LIST_SLOTS 9
#define GALLERY_SCROLL_X 269.0f
#define GALLERY_SCROLL_W 3.0f
#define GALLERY_SCROLL_TOP GALLERY_MOTION_TOP
#define GALLERY_SCROLL_H 464.0f
/* The opaque interior of the authored ViewWin image (gallery_view_bg.png,
 * copied 1:1 from tex_ViewWin.png): black alpha-255 pixels run x=289..899,
 * y=24..515; the white border bands are x=286..288 / x=900..902 and
 * y=21..23 / y=516..518.  Tatie's closeup and the boss x2 drawings are larger
 * than this window, so those drawings are clipped to these exact PC bounds
 * instead of being allowed to paint over the frame and motion list. */
#define GALLERY_VIEW_CLIP_X 289.0f
#define GALLERY_VIEW_CLIP_Y 24.0f
#define GALLERY_VIEW_CLIP_W 611.0f
#define GALLERY_VIEW_CLIP_H 492.0f
/* AnimatorObj's serialized positions in the 960x540 ViewWin:
 *   MonsterPostion (121,-101) -> screen y 371
 *   TatiePostion   (121,-160) -> screen y 430
 * GallaryWatchingPhase.PhaseIn copies the selected entry's position, then
 * moves the animator to (121,-180) (screen y 450) when the stored scale is
 * already x2.  The SizeX1Btn/SizeX2Btn listeners always set
 * (121,-101)/(121,-180), Tatie included, so only her initial view uses 430.
 * The animator's SpriteRenderer has sortingOrder 16 while the gallery Canvas
 * is order 0, so PC draws the artwork over the frame and motion list rather
 * than masking it to the ViewWin interior. */
#define GALLERY_MON_Y 371
#define GALLERY_TATIE_Y 418
#define GALLERY_X2_Y 450

/* Shared optical baseline for the built-in Square cell in hub/gallery text.
 * The square is 7 rows tall versus the Circle's 8; +4.6 puts its bottom on
 * the text baseline while leaving the Circle at +3.6. */
#define GLYPH_SQUARE_DY 4.6f

/* The gallery's own clip bank is native resolution, so the viewer's 100/200
 * Animator scale maps straight to the packed frames.  Fall back to the
 * gameplay bank if the optional pack is absent. */
static Stage *gallery_actor_pack(void)
{
    return g_gallery_actors_loaded ? &g_gallery_actors : &g_actors;
}

static void gallery_actor_canvas(const char *clip, float *max_w, float *max_h)
{
    *max_w = 1.0f;
    *max_h = 1.0f;
    Stage *st = gallery_actor_pack();
    int first = 0, count = 0, loop = 1;
    float fps = 12.0f;
    if (!pack_anim(st, clip, &first, &count, &fps, &loop)) return;
    int tex = -1;
    float w = 0, h = 0;
    if (!pack_aframe(st, first, &tex, &w, &h)) return;
    if (tex >= 0 && tex < st->ntex) {
        *max_w = (float)st->tex[tex].w;
        *max_h = (float)st->tex[tex].h;
    }
}

/* Restore the approved Tatie x1 close-up: fit her 513x637 drawing into the
 * 464 px ViewWin box instead of drawing it at native 1x. */
static float gallery_actor_fit(const char *clip)
{
    float cw = 1.0f, ch = 1.0f;
    gallery_actor_canvas(clip, &cw, &ch);
    float s = fminf(880.0f / cw, GALLERY_ART_H / ch);
    float fit = s >= 1.0f ? floorf(s) : s;
    if (fit > 4.0f) fit = 4.0f;
    return fit;
}

static int ui_file(const char *name, PackTexture *t)
{
    /* Kept resident across a stage, so a menu repopulate must not upload a
     * second copy over it. */
    if (t->tex) return 1;
    char path[256];
    snprintf(path, sizeof(path), "%s/ui/%s", UDONGE_DATA_DIR, name);
    return pack_load_texture_file(path, t);
}

/* Package assets ship inside the VPK.  app0: is the mount the system gives the
 * running application; a hardcoded ux0:app/<title id> path is accepted by
 * Vita3K but refused from inside the app on real hardware, which silently
 * dropped the launch splash and fell back to the built-in text font.  The
 * ux0:app path stays as a fallback for hosts that do not mount app0:. */
#define PACK_TITLE_ID "UDONGCAVE"

/* Both the loader and the boot log use these roots, so a change here can not
 * leave the log describing a path the game never opens. */
static const char *const PACK_ROOTS[] = {
    "app0:",
    "ux0:app/" PACK_TITLE_ID
};
#define PACK_ROOTS_N ((int)(sizeof(PACK_ROOTS) / sizeof(PACK_ROOTS[0])))

static int pack_read(const char *rel, PackTexture *t, int rgb)
{
    char path[256];
    for (int i = 0; i < PACK_ROOTS_N; i++) {
        snprintf(path, sizeof(path), "%s/%s", PACK_ROOTS[i], rel);
        if (rgb ? pack_load_rgb_file(path, t)
                : pack_load_texture_file(path, t))
            return 1;
    }
    return 0;
}

/* The boot splash pool ships inside the VPK and app0: is the only working
 * copy on the Vita (ux0:app is refused there): a stale ux0:data folder can
 * never replace the approved art.
 * tools/check_protected.py fails the build if any image below is missing from
 * the package, unlisted in the build, palettised, or not the exact source
 * bytes. */
static int intro_file(const char *name, PackTexture *t)
{
    char rel[128];
    snprintf(rel, sizeof(rel), "sce_sys/intro/%s", name);
    return pack_read(rel, t, 1);
}

/* Our launch splash is one random entry from this nine-image pool.  The
 * original splash_port stays entry 0; entries 1-8 are the additional art.
 * Only the selected entry is read before the first frame; loading all nine
 * would waste the Vita texture pool. */
static const char *const INTRO_SPLASHES[9] = {
    "splash_port.rgb",
    "splash_pool_1.rgb", "splash_pool_2.rgb", "splash_pool_3.rgb",
    "splash_pool_4.rgb", "splash_pool_5.rgb", "splash_pool_6.rgb",
    "splash_pool_7.rgb", "splash_pool_8.rgb"
};

static int intro_pool_choice = -1;

/* Persist a shuffled deck so every launch in a cycle shows a different image.
 * A fresh boot on this hardware/emulator can otherwise see the same clock and
 * stack address, which made an independent random pick repeat. */
typedef struct {
    uint32_t state;
    uint8_t deck[9];
    uint8_t next;
} IntroShuffle;

static int intro_shuffle_valid(const IntroShuffle *s)
{
    if (s->next > 9) return 0;
    unsigned seen = 0;
    for (int i = 0; i < 9; i++) {
        if (s->deck[i] > 8 || (seen & (1u << s->deck[i]))) return 0;
        seen |= 1u << s->deck[i];
    }
    return 1;
}

static void intro_shuffle_refill(IntroShuffle *s)
{
    for (int i = 0; i < 9; i++) s->deck[i] = (uint8_t)i;
    for (int i = 8; i > 0; i--) {
        s->state = s->state * 1664525u + 1013904223u;
        int j = (int)((s->state >> 16) % (uint32_t)(i + 1));
        uint8_t tmp = s->deck[i];
        s->deck[i] = s->deck[j];
        s->deck[j] = tmp;
    }
    s->next = 0;
}

static int intro_shuffle_read(IntroShuffle *s)
{
    FILE *f = fopen(UDONGE_DATA_DIR "/splash_shuffle.dat", "rb");
    if (!f) return 0;
    size_t n = fread(s, sizeof(*s), 1, f);
    fclose(f);
    return n == 1 && intro_shuffle_valid(s);
}

static int intro_shuffle_write(const IntroShuffle *s)
{
    FILE *f = fopen(UDONGE_DATA_DIR "/splash_shuffle.dat", "wb");
    if (!f) return 0;
    size_t n = fwrite(s, sizeof(*s), 1, f);
    int closed = fclose(f) == 0;
    return n == 1 && closed;
}

static uint32_t intro_seed(void)
{
    uint64_t x = (uint64_t)sceKernelGetSystemTimeWide();
    SceRtcTick tick;
    if (sceRtcGetCurrentTick(&tick) == 0) x ^= tick.tick;
    x ^= (uint64_t)(uintptr_t)&x;
    uint32_t seed = (uint32_t)x ^ (uint32_t)(x >> 32);
    return seed ? seed : 0x6d2b79f5u;
}

static int pick_intro_splash(void)
{
    if (intro_pool_choice < 0) {
        IntroShuffle shuffle;
        if (!intro_shuffle_read(&shuffle)) {
            shuffle.state = intro_seed();
            intro_shuffle_refill(&shuffle);
        }
        if (shuffle.next >= 9) intro_shuffle_refill(&shuffle);
        int idx = (int)shuffle.deck[shuffle.next++];
        /* If the data folder is read-only, the old deck will be read again
         * next boot.  Fall back to fresh clock entropy instead of repeating
         * the same entry forever. */
        intro_pool_choice = intro_shuffle_write(&shuffle) ? idx :
                            (int)(intro_seed() % 9u);
        return intro_pool_choice;
    }
    return intro_pool_choice;
}

static void load_intro_assets(void)
{
    int idx = pick_intro_splash();
    if (!intro_file(INTRO_SPLASHES[idx], &G.ui_intro_port)) {
        /* The pool is packaged, so this only runs for a damaged package. */
        intro_file(INTRO_SPLASHES[0], &G.ui_intro_port);
    }
    /* The developer's Unity card is not ours to redistribute, so it is never
     * put in the VPK.  It comes from the raw Steam data folder, exactly like
     * the old build did; a missing copy simply skips that card. */
    G.ui_intro_dev.tex = 0;
    ui_file("splash_original.png", &G.ui_intro_dev);
    G.ui_intro_ok = G.ui_intro_port.tex != 0;
}

/* TileFade is a 1024x512 grayscale mask that drives the scene transitions
 * (stage entry/exit, game over).  It ships in the VPK and is read only from
 * there, so no data-folder copy can change the fade.  The boot splash no
 * longer uses it: draw_intro() is a plain alpha fade. */
static int fade_file(PackTexture *t)
{
    if (t->tex) return 1;
    return pack_read("sce_sys/fade.rgb", t, 1);
}

/* The title and menu art is extracted from the player's own copy by the
 * converter.  The splash pool is the exception: it ships in the VPK. */
/* fate_font.png is the PC PixelMplus atlas.  The copy inside the VPK is the
 * fallback, so text (notably the no-data popup) draws before any data folder
 * exists. */
static void load_package_font(void)
{
    if (G.ui_fate_font_ok && G.ui_fate_font.tex) return;
    G.ui_fate_font_ok = ui_file("fate_font.png", &G.ui_fate_font);
    if (!G.ui_fate_font_ok)
        G.ui_fate_font_ok = pack_read("sce_sys/fate_font.png",
                                      &G.ui_fate_font, 0);
}

/* Every ui/effect_* sheet gameplay draws, in one list used by both the load and
 * the release: 12.98 MiB of pool at 4 bytes per texel.  A stage pack with any
 * sheet too large for the resident pool frees these for its upload and the end
 * of load_stage() puts them back (see ui_effects_release/ensure). */
#define UI_EFFECT_SHEETS 8
static const char *const UI_EFFECT_FILES[UI_EFFECT_SHEETS] = {
    "effect_red.png", "effect_enemy_break.png", "effect_boss_prelight.png",
    "effect_intro_purple.png", "effect_glow.png", "effect_ring.png",
    "effect_smoke.png", "effect_modular.png"
};

static void ui_effect_sheet_ptrs(PackTexture **out)
{
    out[0] = &G.ui_effect_red;
    out[1] = &G.ui_effect_break;
    out[2] = &G.ui_effect_prelight;
    out[3] = &G.ui_effect_intro;
    out[4] = &G.ui_effect_glow;
    out[5] = &G.ui_effect_ring;
    out[6] = &G.ui_effect_smoke;
    out[7] = &G.ui_effect_modular;
}

static void load_ui_effects(void)
{
    PackTexture *t[UI_EFFECT_SHEETS];
    ui_effect_sheet_ptrs(t);
    /* Load Stage3's white atlas_big_modular first: it is the material for
     * both shard systems in UdonPopEffect, and loading it last could leave
     * the burst on the purple fallback atlas when the pool was fragmented.
     * The rest go largest first.  The 4 MiB intro_purple sheet used to load
     * after three smaller sheets and took 3037 ms on Vita3K because the pool
     * had no whole 4 MiB block left; loading it second keeps the big block. */
    static const int order[UI_EFFECT_SHEETS] = {7, 3, 0, 1, 2, 6, 4, 5};
    G.ui_effect_ok = 1;
    G.ui_effect_red_ok = 0;
    for (int k = 0; k < UI_EFFECT_SHEETS; k++) {
        int i = order[k];
        unsigned int t0 = sceKernelGetProcessTimeLow();
        int ok = ui_file(UI_EFFECT_FILES[i], t[i]);
        npc_diag("ui effect %s: %u ms", UI_EFFECT_FILES[i],
                 (sceKernelGetProcessTimeLow() - t0) / 1000);
        if (i == 0) G.ui_effect_red_ok = ok;
        else if (i >= 1 && i <= 6 && !ok) G.ui_effect_ok = 0;
    }
}

static void load_ui_assets(void)
{
    G.ui_title_ok = ui_file("title_base.png", &G.ui_bg) &&
                    ui_file("title_layer_udon.png", &G.ui_logo1) &&
                    ui_file("title_layer_cave.png", &G.ui_logo2);
    G.ui_title_vignette_ok = ui_file("title_vignette.png", &G.ui_title_vignette);
    /* PC Title.unity バージョンテキスト: PixelMplus12-Regular SDF at 12 px,
     * white, right/bottom aligned.  The converter bakes it from the PC TMP
     * font; the VPK copy keeps the label on older data folders. */
    /* Prefer the packaged label: it has the 2 px transparent padding that
     * stops the Vita cutting the last column of the 3.  An older data folder
     * may still hold the unpadded 29x9 copy. */
    G.ui_version_ok = pack_read("sce_sys/version.png", &G.ui_version, 0);
    if (!G.ui_version_ok)
        G.ui_version_ok = ui_file("version.png", &G.ui_version);
    if (!G.ui_intro_ok) load_intro_assets();
    G.fade_mask_ok = fade_file(&G.fade_mask);
    if (G.fade_mask_ok) gfx_fade_init(G.fade_mask.tex);
    G.ui_menu3_ok = ui_file("menu_option.png", &G.ui_menu2);
    ui_file("menu_gamestart.png", &G.ui_menu_start);
    G.ui_pause_ok = ui_file("menu_header.png", &G.ui_pause_header);
    {
        static const char *pause_labels[5] = {
            "menu_pause_options.png", "menu_stage_select.png",
            "menu_restart.png", "menu_exit.png", "menu_resume.png"
        };
        for (int i = 0; i < 5; i++)
            G.ui_pause_ok = ui_file(pause_labels[i], &G.ui_pause_labels[i]) &&
                            G.ui_pause_ok;
    }
    ui_file("menu_selecter.png", &G.ui_pause_arrow);
    /* GamePhaseView.effectRedSprite: the authored 960x540 "Red" vignette. */
    load_ui_effects();
    /* Rendered from the same PC PixelMplus TMP font as the other labels.
     * Older data folders may not have it; the title then uses text for this
     * one item instead of dropping the Gallery option. */
    ui_file("menu_gallery.png", &G.ui_menu_gallery);
    G.ui_story_ok = ui_file("op_1.png", &G.ui_story) ||
                    ui_file("opening_1.png", &G.ui_story);
    G.ui_story2_ok = ui_file("op_2.png", &G.ui_story2);
    /* The approved screen must be enabled explicitly; the old first load of
     * stage_select_title.png used to set this flag to 1.  Without this the
     * whole level-select screen disappears (the reported regression). */
    G.ui_stage_ok = 1;
    ui_file("stage_name_tentacle.png", &G.ui_stage_names[0]);
    ui_file("stage_name_haku.png", &G.ui_stage_names[1]);
    ui_file("stage_name_will.png", &G.ui_stage_names[2]);
    ui_file("stage_udonge.png", &G.ui_stage_char);
    ui_file("stage_keepout.png", &G.ui_stage_keepout);
    /* Optional for old data folders; the rest of the screen still draws. */
    ui_file("stage_go_start.png", &G.ui_stage_go);
    /* GallaryImage's authored St_D sprite: the floor Gallery sign and hand. */
    ui_file("gallery_sign.png", &G.ui_stage_sign);
    for (int i = 0; i < 3; i++) {
        char name[32];
        snprintf(name, sizeof(name), "stage%d_panel.png", i + 1);
        ui_file(name, &G.ui_stage_panel[i]);
        snprintf(name, sizeof(name), "stage%d_stand.png", i + 1);
        ui_file(name, &G.ui_stage_stand[i]);
    }
    {
        FILE *sf = fopen(UDONGE_DATA_DIR "/story/opening.txt", "rb");
        if (sf) {
            size_t n = fread(G.story_text, 1, sizeof(G.story_text) - 1, sf);
            fclose(sf);
            G.story_text[n] = '\0';
            for (size_t i = 0; i < n; i++) {
                if (G.story_text[i] == '\r') G.story_text[i] = '\n';
            }
        }
        for (int i = 0; i < 3; i++) {
            char path[128];
            snprintf(path, sizeof(path), UDONGE_DATA_DIR "/story/ed_%d.txt", i + 1);
            FILE *ef = fopen(path, "rb");
            if (!ef) continue;
            size_t en = fread(G.ed_text[i], 1, sizeof(G.ed_text[i]) - 1, ef);
            fclose(ef);
            G.ed_text[i][en] = '\0';
        }
        sf = fopen(UDONGE_DATA_DIR "/story/cave.txt", "rb");
        if (sf) {
            size_t n = fread(G.story_text2, 1, sizeof(G.story_text2) - 1, sf);
            fclose(sf);
            G.story_text2[n] = '\0';
            for (size_t i = 0; i < n; i++) {
                if (G.story_text2[i] == '\r') G.story_text2[i] = '\n';
            }
        }
    }

    G.ui_hud_ok = ui_file("hud_tatie.png", &G.ui_hud_tatie) &&
                  ui_file("hud_hp_bg.png", &G.ui_hud_hp_bg) &&
                  ui_file("hud_hp_life.png", &G.ui_hud_hp_life) &&
                  ui_file("hud_hp_frame.png", &G.ui_hud_hp_frame);
    G.ui_hud_tatie_hurt_ok = ui_file("hud_tatie_hurt.png", &G.ui_hud_tatie_hurt);
    G.ui_hud_tatie_low_ok = ui_file("hud_tatie_low.png", &G.ui_hud_tatie_low);
    G.ui_hud_tatie_saimin_ok = ui_file("hud_tatie_saimin.png", &G.ui_hud_tatie_saimin);
    G.ui_hud_tatie_damage_ok = ui_file("hud_tatie_damage.png",
                                       &G.ui_hud_tatie_damage);
    G.ui_damage_digits_ok = ui_file("damage_digits.png",
                                    &G.ui_damage_digits);
    /* Exact PC textures extracted from sharedassets0/sharedassets3.  These
     * are optional so an older data folder still boots; the corresponding
     * effect only draws when its texture is resident. */
    G.ui_shot_fire_ok = ui_file("minifire.png", &G.ui_shot_fire);
    G.ui_recovery_fx_ok = ui_file("recovery_effect.png", &G.ui_recovery_fx);
    G.ui_enemy7_orb_ok = ui_file("enemy7_orb.png", &G.ui_enemy7_orb);
    G.ui_attack_effect_ok = ui_file("attack_effect.png", &G.ui_attack_effect);
    G.ui_save_effect_ok = ui_file("save_effect_blue.png", &G.ui_save_effect);
    G.ui_hud_tatie_blink_ok = ui_file("hud_tatie_blink.png", &G.ui_hud_tatie_blink);
    G.ui_gage_ok = ui_file("escape_gage_base.png", &G.ui_gage_base) &&
                   ui_file("escape_gage_bar.png", &G.ui_gage_bar) &&
                   ui_file("escape_key_base.png", &G.ui_key_base) &&
                   ui_file("escape_key_left.png", &G.ui_key_left) &&
                   ui_file("escape_key_right.png", &G.ui_key_right);
    /* GameUiView's breathing/blink portrait loops.  The actor bank was
     * globally downscaled to fit Vita memory, so these UI frames are loaded
     * separately at their authored 306px width and drawn at the exact
     * TatieImage rect position. */
    G.ui_tatie_idle_ok = 1;
    for (int i = 0; i < 10; i++) {
        char name[32];
        snprintf(name, sizeof(name), "hud_tatie_%02d.png", i);
        if (!ui_file(name, &G.ui_tatie_idle[i])) { G.ui_tatie_idle_ok = 0; break; }
    }
    G.ui_tatie_blink_ok = 1;
    for (int i = 0; i < 10; i++) {
        char name[32];
        snprintf(name, sizeof(name), "hud_tatie_%02d.png", i + 10);
        if (!ui_file(name, &G.ui_tatie_blink[i])) { G.ui_tatie_blink_ok = 0; break; }
    }
    /* GameUiView's hurt/low/saimin clips.  The single hud_tatie_* stills
     * loaded above remain the fallback for old data folders. */
    G.ui_tatie_hurt_ok = 1;
    for (int i = 0; i < 8; i++) {
        char name[32];
        snprintf(name, sizeof(name), "hud_tatie_%02d.png", i + 20);
        if (!ui_file(name, &G.ui_tatie_hurt[i])) { G.ui_tatie_hurt_ok = 0; break; }
    }
    G.ui_tatie_low_ok = 1;
    for (int i = 0; i < 10; i++) {
        char name[32];
        snprintf(name, sizeof(name), "hud_tatie_%02d.png", i + 28);
        if (!ui_file(name, &G.ui_tatie_low[i])) { G.ui_tatie_low_ok = 0; break; }
    }
    G.ui_tatie_saimin_ok = 1;
    for (int i = 0; i < 7; i++) {
        char name[32];
        snprintf(name, sizeof(name), "hud_tatie_%02d.png", i + 38);
        if (!ui_file(name, &G.ui_tatie_saimin[i])) { G.ui_tatie_saimin_ok = 0; break; }
    }
    ui_file("save_point.png", &G.ui_save);
    /* PC Player/SpiderWebMode overlay; optional for older data folders. */
    ui_file("boss_web.png", &G.ui_boss_web);
    /* GameUiView.zamenImage's exact udonge_za-men overlay. */
    ui_file("zamen_effect.png", &G.ui_zamen);
    /* PC GameOver scene: one result CG per FuckingEnemyId, overlaid with the
     * cave/GAME OVER frame and the fate text from TextTable GO<id>. */
    G.ui_gameover_frame_ok = ui_file("gameover_frame.png", &G.ui_gameover_frame);
    /* PixelMplus12 at TMP size 20: the exact PC GameOver fate font, one
     * 10x24 ASCII cell per character.  Also shipped inside the VPK so a
     * clean install has the font before the data folder is copied. */
    load_package_font();
    /* The result CGs are fallback stills only; the real screens animate from
     * hg/<id>.udp.  Preloading all 17 at boot exhausted the Vita texture pool
     * and made later portrait/capture/game-over uploads fail silently, so each
     * still is opened only when its streamed pack is unavailable. */
    for (int i = 0; i < 17; i++) {
        char path[256];
        snprintf(path, sizeof(path), "%s/ui/go_%d.txt", UDONGE_DATA_DIR, i);
        FILE *gf = fopen(path, "rb");
        if (!gf) continue;
        size_t n = fread(G.go_text[i], 1, sizeof(G.go_text[i]) - 1, gf);
        fclose(gf);
        G.go_text[i][n] = '\0';
        for (size_t k = 0; k < n; k++) {
            if (G.go_text[i][k] == '\r') G.go_text[i][k] = '\n';
        }
    }
    G.ui_option_ok = ui_file("option_title.png", &G.ui_opt_title) &&
                     ui_file("option_audio.png", &G.ui_opt_audio) &&
                     ui_file("option_back.png", &G.ui_opt_back) &&
                     ui_file("option_bgm.png", &G.ui_opt_bgm) &&
                     ui_file("option_se.png", &G.ui_opt_se) &&
                     ui_file("option_keyconfig.png", &G.ui_opt_keybox);
    /* Optional so an older data folder still gets the rest of Options. */
    ui_file("option_gallery_unlock.png", &G.ui_opt_gallery_unlock);
    ui_file("option_gallery_lock.png", &G.ui_opt_gallery_lock);
    G.ui_key_labels_ok = ui_file("key_jump.png", &G.ui_key_jump) &&
                         ui_file("key_close.png", &G.ui_key_close) &&
                         ui_file("key_fire.png", &G.ui_key_fire) &&
                         ui_file("key_menu.png", &G.ui_key_menu) &&
                         ui_file("key_ok.png", &G.ui_key_ok) &&
                         ui_file("key_cancel.png", &G.ui_key_cancel) &&
                         ui_file("value_cross.png", &G.ui_key_cross) &&
                         ui_file("value_circle.png", &G.ui_key_circle) &&
                         ui_file("value_start.png", &G.ui_key_start) &&
                         ui_file("value_fire.png", &G.ui_key_r1) &&
                         ui_file("value_triangle.png", &G.ui_key_triangle);
}

static int g_ui_trimmed = 0;
static double g_ui_freed_mb = 0.0;

static void ui_release(PackTexture *t)
{
    if (t->tex) {
        g_ui_freed_mb += (double)t->w * (double)t->h * 4.0 / 1048576.0;
        GLuint tex = t->tex;
        glDeleteTextures(1, &tex);
    }
    memset(t, 0, sizeof(*t));
}

/* The ui/effect_* sheets are the largest pool blocks gameplay does not need
 * while a stage is being uploaded.  Stage 2's pack needs single allocations
 * (10.34 / 9.71 / 8.35 MiB) that the pool only has with these out of the way,
 * so they are freed before every stage upload and put back on the first
 * gameplay frame that would draw them.  If they do not fit afterwards, the
 * draws that need them are skipped rather than the stage failing to load. */
static int g_ui_effects_pending;   /* 0 resident, 1 freed, 2 reload failed */

static void ui_effects_release(void)
{
    PackTexture *t[UI_EFFECT_SHEETS];
    ui_effect_sheet_ptrs(t);
    double before = g_ui_freed_mb;
    for (int i = 0; i < UI_EFFECT_SHEETS; i++) ui_release(t[i]);
    G.ui_effect_red_ok = 0;
    G.ui_effect_ok = 0;
    g_ui_effects_pending = 1;
    double freed_mb = g_ui_freed_mb - before;
    if (freed_mb > 0.0) {
        npc_diag("ui effects released %.2f MiB", freed_mb);
        npc_diag_mem("after ui effect release");
    }
}

static void ui_effects_ensure(void)
{
    if (g_ui_effects_pending != 1) return;
    g_ui_effects_pending = 0;
    unsigned int t0 = sceKernelGetProcessTimeLow();
    load_ui_effects();
    if (!G.ui_effect_ok || !G.ui_effect_red_ok) g_ui_effects_pending = 2;
    npc_diag("ui effects reloaded ok=%d red=%d modular=%d in %u ms",
             G.ui_effect_ok, G.ui_effect_red_ok, G.ui_effect_modular.tex != 0,
             (sceKernelGetProcessTimeLow() - t0) / 1000);
    npc_diag_mem("after ui effect reload");
}

/* Menu-only art is released before the stage pack is uploaded.  Stage 1's
 * 68 MiB background layers originally left too little for more than the
 * 0.25 MiB floor-tentacle bank; the 224 MiB pool and heap split now leave
 * room for the six native Stage-1 banks and Stage 3's lean e13 movement bank.
 * The HUD portrait loops, pause menu, damage vignette, gameplay effects,
 * font and fade mask stay resident. */
static void trim_ui_for_stage(void)
{
    if (g_ui_trimmed) return;
    ui_release(&G.ui_bg);
    ui_release(&G.ui_logo1);
    ui_release(&G.ui_logo2);
    ui_release(&G.ui_title_vignette);
    ui_release(&G.ui_story);
    ui_release(&G.ui_story2);
    for (int i = 0; i < 3; i++) {
        ui_release(&G.ui_stage_panel[i]);
        ui_release(&G.ui_stage_stand[i]);
        ui_release(&G.ui_stage_names[i]);
    }
    ui_release(&G.ui_stage_char);
    ui_release(&G.ui_stage_keepout);
    ui_release(&G.ui_stage_sign);
    ui_release(&G.ui_stage_go);
    G.ui_title_ok = 0;
    G.ui_title_vignette_ok = 0;
    G.ui_story_ok = 0;
    G.ui_story2_ok = 0;
    /* The launch cards are never shown again once the title is up. */
    ui_release(&G.ui_intro_port);
    ui_release(&G.ui_intro_dev);
    ui_release(&g_intro_credit);
    g_intro_credit_tried = 1;
    /* The shared actor bank's gallery/H drawings are not used by a stage; the
     * 39 bullet frames and the Stage-2 spider web stay resident. */
    if (g_actors_loaded) {
        pack_keep_clip_textures(&g_actors, "bullet/", "e15/");
        g_actors_trimmed = 1;
    }
    g_ui_trimmed = 1;
    npc_diag("trim released %.2f MiB of menu art", g_ui_freed_mb);
    npc_diag_mem("after trim");
}

/* Called by every screen that can be entered from gameplay, after the stage
 * and its banks have been released.  ui_file() keeps the resident HUD/menu
 * textures, so this only re-uploads what trim_ui_for_stage() freed. */
static void restore_ui_after_stage(void)
{
    if (!g_ui_trimmed) return;
    g_ui_trimmed = 0;
    load_ui_assets();
    /* load_ui_assets() put the effect sheets back too. */
    if (g_ui_effects_pending == 1) g_ui_effects_pending = 0;
}

static void reload_actor_pack(void)
{
    if (!g_actors_trimmed) return;
    clip_lookup_clear();
    if (g_actors_loaded) { pack_free(&g_actors); g_actors_loaded = 0; }
    /* load_actor_pack() reloads pl.udp unconditionally.  Free the resident
     * player pack first or its textures and file buffer are overwritten on
     * every return to the gallery/game-over after a stage. */
    if (g_player_anim_loaded) { pack_free(&g_player_anim); g_player_anim_loaded = 0; }
    g_actors_trimmed = 0;
    load_actor_pack();
}

/* GamePhase compares PlayerDownCount against PlayerDownSetCount directly.
 * The authored values are 5 for the first knockdown and +10 to both counters
 * after every escape; there is no difficulty scaling in the PC script. */
static int escape_press_need(int pc_presses)
{
    return pc_presses > 1 ? pc_presses : 1;
}

static void load_stats(void)
{
    FILE *f = fopen(UDONGE_DATA_DIR "/stats.dat", "r");
    if (!f) return;
    char line[256];
    if (!fgets(line, sizeof(line), f)) { fclose(f); return; }
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == 'P') {
            int a, b, c, d;
            if (sscanf(line + 1, "%d %d %d %d", &a, &b, &c, &d) == 4) {
                g_player_hp = a; g_melee_dmg = b; g_bullet_dmg = c; g_down_count = d;
            }
        } else if (line[0] == 'E' && g_nstats < 64) {
            EnemyStat e;
            memset(&e, 0, sizeof(e));
            if (sscanf(line + 1, "%d %d %d %d %d %f %d %d",
                       &e.id, &e.hp, &e.atk, &e.dmg_flame, &e.muteki,
                       &e.knockback, &e.boss, &e.gameover) >= 6) {
                g_stats[g_nstats++] = e;
            }
        }
    }
    fclose(f);
}

static const EnemyStat *stat_for(int id)
{
    for (int i = 0; i < g_nstats; i++) {
        if (g_stats[i].id == id) return &g_stats[i];
    }
    return NULL;
}

/* The three authored boss records have 225 HP.  The owner asked for 30% more:
 * 225 * 130% = 292.5, rounded to the nearest whole HP (293).  The Stage 3
 * final boss gets a second owner request of 20% more: 293 * 120% = 351.6,
 * rounded to 352.  Non-boss enemies keep their authored HP. */
static int enemy_hp_with_boss_bonus(int hp, int boss, int id)
{
    if (!boss) return hp;
    int total = (hp * 13 + 5) / 10;
    if (id == 14) total = (total * 12 + 5) / 10;
    return total;
}

static int default_gameover_for(int id)
{
    switch (id) {
        case 1: case 8: return 1;
        case 2: return 2;
        case 3: return 3;
        case 4: return 4;
        case 9: return 8;
        case 10: return 10;
        case 11: return 11;
        case 12: return 12;
        case 13: return 13;
        case 14: return 16;
        default: return 0;
    }
}

static void audio_apply_volumes(void)
{
    audio_set_bgm_volume(G.bgm_volume);
    audio_set_se_volume(G.se_volume);
}

static size_t save_read_bytes(const char *path, unsigned char *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return n;
}

static int save_write_bytes(const char *path, const unsigned char *buf, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(buf, 1, n, f) == n && fflush(f) == 0;
    if (fclose(f) != 0) ok = 0;
    return ok;
}

static int save_load_file(const char *path)
{
    unsigned char buf[18];
    size_t n = save_read_bytes(path, buf, sizeof(buf));
    int valid = 0;
    if (n >= 8 && (memcmp(buf, "UDS1", 4) == 0 || memcmp(buf, "UDS2", 4) == 0 ||
                   memcmp(buf, "UDS3", 4) == 0 || memcmp(buf, "UDS4", 4) == 0 ||
                   memcmp(buf, "UDS5", 4) == 0 || memcmp(buf, "UDS6", 4) == 0)) {
        G.cleared = buf[4] | (buf[5] << 8) | (buf[6] << 16) | (buf[7] << 24);
        valid = 1;
    }
    if (n >= 10 && (memcmp(buf, "UDS2", 4) == 0 || memcmp(buf, "UDS3", 4) == 0 ||
                    memcmp(buf, "UDS4", 4) == 0 || memcmp(buf, "UDS5", 4) == 0 ||
                    memcmp(buf, "UDS6", 4) == 0)) {
        G.bgm_volume = buf[8] > 10 ? 10 : buf[8];
        G.se_volume = buf[9] > 5 ? 5 : buf[9];
    }
    if (n >= 14 && (memcmp(buf, "UDS4", 4) == 0 || memcmp(buf, "UDS5", 4) == 0 ||
                    memcmp(buf, "UDS6", 4) == 0)) {
        G.fucked = buf[10] | (buf[11] << 8) | (buf[12] << 16) | (buf[13] << 24);
    }
    if (n >= 16 && (memcmp(buf, "UDS5", 4) == 0 || memcmp(buf, "UDS6", 4) == 0)) {
        G.op_seen = buf[14] ? 1 : 0;
        G.ed_seen = buf[15] ? 1 : 0;
    }
    if (n >= 17 && memcmp(buf, "UDS6", 4) == 0)
        G.gallery_unlock_all = buf[16] ? 1 : 0;
    return valid;
}

static void load_save(void)
{
    if (save_load_file(UDONGE_DATA_DIR "/save.dat")) return;
    /* A corrupt or missing primary file falls back to the last committed
     * copy written by save_save(). */
    save_load_file(UDONGE_DATA_DIR "/save.dat.bak");
}

/* The baked PC OP/ED pages are the exact PixelMplus proportional text at the
 * authored 17.52 px / 19 px layout.  The opening and ending use the same six
 * images as the gallery, each with its per-character cursor table. */
static void load_oped_text_assets(void)
{
    static const char *files[6] = {
        "oped_op_1.png", "oped_op_2.png", "oped_ed_1.png",
        "oped_ed_2.png", "oped_ed_3.png", "oped_ed_4.png"
    };
    for (int i = 0; i < 6; i++) {
        if (!G.ui_oped_text_ok[i])
            G.ui_oped_text_ok[i] = ui_file(files[i], &G.ui_oped_text[i]);
    }
}

/* OPBasePhase: one second of image hold, then one character every three
 * 60 Hz frames (20 chars/s). */
static int oped_typewriter(float t, int n)
{
    if (t < 1.0f) return 0;
    int shown = 1 + (int)((t - 1.0f) * 20.0f);
    if (shown > n) shown = n;
    if (shown < 0) shown = 0;
    return shown;
}

/* Result/Gallery/ED art is several megabytes of full-screen textures.  Keep
 * it out of the boot working set and load each screen when it is first used,
 * as the PC scenes do. */
static void load_clear_assets(void)
{
    if (G.ui_clear_ok) return;
    G.ui_clear_ok = ui_file("clear_bg.png", &G.ui_clear_bg) &&
                    ui_file("clear_door.png", &G.ui_clear_door) &&
                    ui_file("clear_title.png", &G.ui_clear_title) &&
                    ui_file("clear_rays.png", &G.ui_clear_rays) &&
                    ui_file("clear_udonge.png", &G.ui_clear_udonge) &&
                    ui_file("clear_udonge_shadow.png", &G.ui_clear_shadow) &&
                    ui_file("clear_white.png", &G.ui_clear_white);
    for (int s = 0; s < 3; s++) {
        int n = (s == 2) ? 8 : 3;
        for (int i = 0; i < n; i++) {
            char name[40];
            snprintf(name, sizeof(name), "clear_stage%d_%c.png", s + 1, 'a' + i);
            G.ui_clear_icon_ok[s][i] = ui_file(name, &G.ui_clear_icon[s][i]);
        }
    }
}

static void load_ed_assets(void)
{
    if (G.ui_ed_ok[0]) return;
    for (int i = 0; i < 4; i++) {
        /* The final credits page ships a VPK-only copy with the port credit
         * baked in, so the raw Steam ui/ed_4.png is never modified.  Use the
         * package copy first and fall back to the player's data if it is
         * missing (for example, a damaged package). */
        if (i == 3 && pack_read("sce_sys/credits_ed_4.png",
                                &G.ui_ed_page[i], 0)) {
            G.ui_ed_ok[i] = 1;
            continue;
        }
        char name[24];
        snprintf(name, sizeof(name), "ed_%d.png", i + 1);
        G.ui_ed_ok[i] = ui_file(name, &G.ui_ed_page[i]);
    }
}

static void free_gallery_anim(void)
{
    if (G.gallery_h_loaded) {
        pack_stream_close(&G.gallery_hstage);
        G.gallery_h_loaded = 0;
    }
    if (g_gallery_actors_loaded) {
        pack_free(&g_gallery_actors);
        g_gallery_actors_loaded = 0;
        g_gallery_pack_name[0] = '\0';
    }
    G.gallery_anim_t = 0.0f;
}

static void load_gallery_actor_pack(const char *name)
{
    if (g_gallery_actors_loaded && strcmp(g_gallery_pack_name, name) == 0) return;
    if (g_gallery_actors_loaded) {
        pack_free(&g_gallery_actors);
        g_gallery_actors_loaded = 0;
        g_gallery_pack_name[0] = '\0';
    }
    char path[256];
    snprintf(path, sizeof(path), "%s/gallery/%s.udp", UDONGE_DATA_DIR, name);
    g_gallery_actors_loaded = pack_load(&g_gallery_actors, path);
    if (g_gallery_actors_loaded) {
        pack_set_pixel_perfect(&g_gallery_actors);
        snprintf(g_gallery_pack_name, sizeof(g_gallery_pack_name), "%s", name);
    }
}

/* PC level11's GallarySelectPhaseView.  The scene has three title rows:
 * nine monsters, thirteen game-over scenes (10 + 3) and three Other entries.
 * The game-over serialized list is deliberately not sorted by id; this is the
 * row order authored in the prefab.
 *
 * 66 px SelectWin buttons, 17.87 px gaps and the layout-group origins below
 * are the exact values from level11. */
#define GALLERY_MONSTER_COUNT 9
#define GALLERY_GAMEOVER_COUNT 13
#define GALLERY_OTHER_COUNT 3
#define GALLERY_COUNT 25
#define GALLERY_BTN_STEP 83.87f
/* WatchingPhaseView's CanvasGroup DOFade(1, .25).  This is the fade used
 * when ViewWin opens from the select grid. */
#define GALLERY_VIEW_FADE 0.25f

static const int GALLERY_GAMEOVER_NO[GALLERY_GAMEOVER_COUNT] = {
    0, 1, 2, 3, 4, 11, 8, 10, 12, 13, 14, 15, 16
};

/* Release gate: the approved gallery uses the authored openClearNo/ed_seen
 * gating below.  Set to 1 only while the gallery is being reviewed. */
#define GALLERY_TEST_UNLOCK 0

/* GalleryBtnView.btnData.openClearNo, extracted from the authored level11
 * prefabs.  GallarySceneBase only instantiates a button when
 * openClearNo <= MasterLoader.SaveData.ClearStageId, so these also drive the
 * dynamic layout: locked buttons are not simply holes, the row collapses. */
static const int GALLERY_MONSTER_OPEN[GALLERY_MONSTER_COUNT] = {
    1, 1, 1, 2, 2, 2, 2, 3, 3
};
static const int GALLERY_GAMEOVER_OPEN[GALLERY_GAMEOVER_COUNT] = {
    1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3
};
/* OtherBtn1 = Tatie, OtherBtn2 = OP, OtherBtn3 = ED. */
static const int GALLERY_OTHER_OPEN[GALLERY_OTHER_COUNT] = {
    3, 1, 3
};

/* The baked PC InImage crops, in the same on-screen order. */
/* Every distinct animeData label, baked from the PC TMP font at its 18 px
 * authored size.  The order is shared with build/gen_gallery_ui.py. */
static const char *GALLERY_MOTION_LABEL_FILES[GALLERY_MOTION_LABEL_COUNT] = {
    "gallery_motion_00.png", "gallery_motion_01.png",
    "gallery_motion_02.png", "gallery_motion_03.png",
    "gallery_motion_04.png", "gallery_motion_05.png",
    "gallery_motion_06.png", "gallery_motion_07.png",
    "gallery_motion_08.png", "gallery_motion_09.png",
    "gallery_motion_10.png", "gallery_motion_11.png",
    "gallery_motion_12.png", "gallery_motion_13.png",
    "gallery_motion_14.png", "gallery_motion_15.png",
    "gallery_motion_16.png", "gallery_motion_17.png",
    "gallery_motion_18.png", "gallery_motion_19.png",
    "gallery_motion_20.png", "gallery_motion_21.png",
    "gallery_motion_22.png", "gallery_motion_23.png",
    "gallery_motion_24.png", "gallery_motion_25.png",
    "gallery_motion_26.png", "gallery_motion_27.png",
    "gallery_motion_28.png", "gallery_motion_29.png",
    "gallery_motion_30.png"
};

static const char *GALLERY_MOTION_LABEL_TEXT[GALLERY_MOTION_LABEL_COUNT] = {
    "Standing", "Attack", "Fuck", "Ejaculation", "Jump", "Move",
    "Face clinging", "Intrusion", "Excretion",
    "Post-excretion standby", "Shooting", "Capture attack",
    "Capture & Fuck", "Back1", "Back2", "Back: Ejaculation",
    "Fellation", "Fellation: Ejaculation", "Missionary",
    "Missionary Ejaculation", "Standing Missionary",
    "Standing Missionary Ej", "Handjob", "Handjob Ejaculation",
    "3P", "3P Ejaculation", "Hypnosis", "Standing(70%)",
    "Standing(40%)", "Damage", "Hypnosis Mode"
};

static const char *GALLERY_BTN_FILES[GALLERY_COUNT] = {
    "gallery_btn_mon01.png", "gallery_btn_mon02.png",
    "gallery_btn_mon03.png", "gallery_btn_mon04.png",
    "gallery_btn_mon05.png", "gallery_btn_mon06.png",
    "gallery_btn_mon07.png", "gallery_btn_mon08.png",
    "gallery_btn_mon09.png",
    "gallery_btn_go01.png", "gallery_btn_go02.png",
    "gallery_btn_go03.png", "gallery_btn_go04.png",
    "gallery_btn_go05.png", "gallery_btn_go06.png",
    "gallery_btn_go07.png", "gallery_btn_go08.png",
    "gallery_btn_go09.png", "gallery_btn_go10.png",
    "gallery_btn_go11.png", "gallery_btn_go12.png",
    "gallery_btn_go13.png",
    "gallery_btn_oth01.png", "gallery_btn_oth02.png",
    "gallery_btn_oth03.png"
};

static void load_gallery_assets(void)
{
    if (G.ui_gallery_ok) return;
    G.ui_gallery_ok = ui_file("gallery_bg.png", &G.ui_gallery_bg);
    for (int i = 0; i < GALLERY_COUNT; i++)
        G.ui_gallery_btn_ok[i] = ui_file(GALLERY_BTN_FILES[i], &G.ui_gallery_btn[i]);
    ui_file("gallery_whitebtn.png", &G.ui_gallery_whitebtn);
    ui_file("gallery_button_frame.png", &G.ui_gallery_frame);
    ui_file("gallery_select.png", &G.ui_gallery_select);
    ui_file("gallery_view_bg.png", &G.ui_gallery_view_bg);
    ui_file("gallery_room.png", &G.ui_gallery_room);
    ui_file("gallery_hdr_monsters.png", &G.ui_gallery_hdr_monsters);
    ui_file("gallery_hdr_gameover.png", &G.ui_gallery_hdr_gameover);
    ui_file("gallery_hdr_others.png", &G.ui_gallery_hdr_others);
    ui_file("gallery_motion_title.png", &G.ui_gallery_motion_title);
    ui_file("gallery_x1.png", &G.ui_gallery_x1);
    ui_file("gallery_x2.png", &G.ui_gallery_x2);
    for (int i = 0; i < GALLERY_MOTION_LABEL_COUNT; i++)
        G.ui_gallery_motion_label_ok[i] =
            ui_file(GALLERY_MOTION_LABEL_FILES[i],
                    &G.ui_gallery_motion_label[i]);
    static const char *oped_files[6] = {
        "oped_op_1.png", "oped_op_2.png", "oped_ed_1.png",
        "oped_ed_2.png", "oped_ed_3.png", "oped_ed_4.png"
    };
    for (int i = 0; i < 6; i++)
        G.ui_oped_text_ok[i] = ui_file(oped_files[i], &G.ui_oped_text[i]);
    load_ed_assets();
}

static int save_magic_valid(const unsigned char *buf, size_t n)
{
    return n >= 8 && (memcmp(buf, "UDS1", 4) == 0 || memcmp(buf, "UDS2", 4) == 0 ||
                      memcmp(buf, "UDS3", 4) == 0 || memcmp(buf, "UDS4", 4) == 0 ||
                      memcmp(buf, "UDS5", 4) == 0 || memcmp(buf, "UDS6", 4) == 0);
}

static void save_save(void)
{
    unsigned char buf[18] = {'U', 'D', 'S', '6',
                             (unsigned char)(G.cleared & 255),
                             (unsigned char)((G.cleared >> 8) & 255),
                             (unsigned char)((G.cleared >> 16) & 255),
                             (unsigned char)((G.cleared >> 24) & 255),
                             (unsigned char)G.bgm_volume,
                             (unsigned char)G.se_volume,
                             (unsigned char)(G.fucked & 255),
                             (unsigned char)((G.fucked >> 8) & 255),
                             (unsigned char)((G.fucked >> 16) & 255),
                             (unsigned char)((G.fucked >> 24) & 255),
                             (unsigned char)(G.op_seen ? 1 : 0),
                             (unsigned char)(G.ed_seen ? 1 : 0),
                             (unsigned char)(G.gallery_unlock_all ? 1 : 0),
                             0};
    const char *final = UDONGE_DATA_DIR "/save.dat";
    const char *tmp = UDONGE_DATA_DIR "/save.dat.tmp";
    const char *bak = UDONGE_DATA_DIR "/save.dat.bak";

    /* Never write over the only valid save: build the replacement in a
     * temporary file, read it back, keep the previous file as .bak, then
     * rename.  UDS6 adds the gallery test switch after the UDS5 fields. */
    if (!save_write_bytes(tmp, buf, sizeof(buf))) {
        remove(tmp);
        return;
    }
    unsigned char check[18];
    if (save_read_bytes(tmp, check, sizeof(check)) != sizeof(check) ||
        memcmp(check, buf, sizeof(buf)) != 0) {
        remove(tmp);
        return;
    }
    unsigned char old[18];
    size_t old_n = save_read_bytes(final, old, sizeof(old));
    int have_old = save_magic_valid(old, old_n);
    int bak_ok = 0;
    if (have_old) {
        unsigned char bcheck[18];
        bak_ok = save_write_bytes(bak, old, old_n) &&
                 save_read_bytes(bak, bcheck, old_n) == old_n &&
                 memcmp(bcheck, old, old_n) == 0;
    }

    if (rename(tmp, final) != 0) {
        if (bak_ok) {
            /* The verified backup makes removing the old primary safe. */
            remove(final);
            if (rename(tmp, final) != 0) {
                (void)save_write_bytes(final, old, old_n);
                remove(tmp);
            }
        } else {
            /* No verified backup: keep the existing primary untouched. */
            remove(tmp);
        }
    }
}

static void enter_option(void)
{
    G.state = ST_OPTION;
    G.opt_sel = 0;
    G.opt_prev_up = G.opt_prev_down = G.opt_prev_left = G.opt_prev_right = 0;
}

/* Approved Vita Start menu: PC MenuPhase keeps its order and adds the
 * requested Restart, with Exit and Resume closing the list. */
enum {
    PAUSE_OPTIONS = 0, PAUSE_STAGE_SELECT, PAUSE_RESTART, PAUSE_EXIT,
    PAUSE_RESUME, PAUSE_ROW_COUNT
};

static void leave_option(void)
{
    if (G.opt_from_pause) {
        G.opt_from_pause = 0;
        G.state = ST_PAUSE;
        G.sel = PAUSE_OPTIONS;
        return;
    }
    G.state = ST_TITLE;
    G.sel = 2;
    G.title_anim = 3.0f;
    audio_play_bgm("0_Title");
}

static void title_music(void)
{
    audio_play_bgm("0_Title");
}

static void load_stage(int idx);
static int stage1_room_at(float x, float y);
static void update_camera(float dt);
static void settle_player_on_floor(float max_drop, float max_lift);
static void ground_static_enemies(void);
static void select_reset_shots(void);

static void enter_story(void)
{
    release_stage_art();
    restore_ui_after_stage();
    load_oped_text_assets();
    G.state = ST_STORY;
    G.story_page = 0;
    G.story_lock = 1;
    G.story_t = 0;
    audio_stop_bgm();
}

static void enter_stage_select(void)
{
    release_stage_art();
    restore_ui_after_stage();
    reload_actor_pack();
    G.state = ST_SELECT;
    G.sel = -1;
    G.select_px = 105.3f;
    G.select_py = STAGE_FLOOR_Y;
    G.select_vy = 0.0f;
    G.select_on_ground = 1;
    G.select_jumps = 0;
    G.select_jump_frames = 0;
    G.select_stand = -1;
    G.select_walk_t = 0.0f;
    G.select_move_dir = 1;
    G.select_walking = 0;
    G.select_gallery_hop_state = 0;
    G.select_gallery_hop_t = 0.0f;
    G.select_gallery_hop = 0.0f;
    G.select_gallery_hop_lo = 0.0f;
    G.select_gallery_return_from = 0.0f;
    G.select_mix[0] = G.select_mix[1] = G.select_mix[2] = 0.0f;
    G.select_anim_t = 0.0f;
    G.select_transition = 0;
    G.checkpoint_valid = 0;   /* PC StageSelectBase resets the session retry */
    G.prev_left = G.prev_right = 0;
    G.select_pstate = PS_STAND;
    G.select_pstate_t = 0.0f;
    G.select_shot_i = 0;
    G.select_muzzle_done = 0;
    G.select_muzzle_t = 0.0f;
    G.select_muzzle_x = G.select_muzzle_y = 0.0f;
    G.select_muzzle_flip = 0;
    G.select_prev_fire = 0;
    select_reset_shots();
    free_gallery_anim();
    audio_play_bgm("StageSelect");
}

static void leave_story(void)
{
    /* OP_EDSceneBase.Exit: FadeIn(1) cover, then StageSelect's 0.5 s reveal. */
    G.fade_pending = 18;
    G.fade_state = 1;
    G.fade_t = 0.0f;
    G.fade_dur = 1.0f;
}

static int clear_count(void)
{
    if (G.cleared & (1 << 5)) return 3;
    if (G.cleared & (1 << 4)) return 2;
    if (G.cleared & (1 << 3)) return 1;
    return 0;
}

static int gallery_available(int idx)
{
    if (idx < 0 || idx >= GALLERY_COUNT) return 0;
    /* Options -> Gallery : Unlock is the only runtime override.  The
     * compile-time review gate stays 0 in the shipping build. */
    if (G.gallery_unlock_all) return 1;
#if GALLERY_TEST_UNLOCK
    return 1;
#endif
    int clear = clear_count();
    if (idx < GALLERY_MONSTER_COUNT)
        return GALLERY_MONSTER_OPEN[idx] <= clear;
    if (idx < GALLERY_MONSTER_COUNT + GALLERY_GAMEOVER_COUNT)
        return GALLERY_GAMEOVER_OPEN[idx - GALLERY_MONSTER_COUNT] <= clear;
    int j = idx - GALLERY_MONSTER_COUNT - GALLERY_GAMEOVER_COUNT;
    /* PC also waits for EdBrowsingFlg before it instantiates OtherBtn3.  The
     * owner requested that a Stage 3 clear put the ending in the gallery even
     * when the player leaves before the ED finishes, so the authored openClearNo
     * is the gate here.  ed_seen still decides whether a later Stage 3 clear
     * replays the ED. */
    return GALLERY_OTHER_OPEN[j] <= clear;
}

static int gallery_first_visible(void)
{
    for (int i = 0; i < GALLERY_COUNT; i++)
        if (gallery_available(i)) return i;
    return 0;
}

/* Every player animation captured from the PC scenes, including the H
 * states played immediately before the game-over screen.  The gallery's
 * CHARACTER entry plays this list, so those drawings are watchable there
 * too. */
static const char *PLAYER_GALLERY_CLIPS[] = {
    "pl/stand", "pl/stand_pose", "pl/run", "pl/crouch", "pl/crouch_up",
    "pl/jump_up", "pl/jump", "pl/jump_btm", "pl/tyakuti",
    "pl/shot_stand", "pl/shot_air", "pl/attack1", "pl/attack2",
    "pl/jump_attack", "pl/down", "pl/down2", "pl/run_attack1",
    "pl/run_attack2", "pl/saimin", "pl/H_saimin",
    "pl/red_H0", "pl/red_H1", "pl/red_H1_1", "pl/red_H2", "pl/red_H3",
    "pl/red_H4", "pl/red_H4_1", "pl/red_H5", "pl/red_H6",
    "pl/red_H_loop"
};

/* Authored Unity pivots (feet point) for every player drawing.  They differ
 * by a few source pixels, and using them keeps all 30 animations on the same
 * ground line instead of letting each canvas's transparent padding move the
 * character up or down. */
typedef struct {
    const char *clip;
    float px, py;
} GalleryPlayerPivot;

static const GalleryPlayerPivot PLAYER_PIVOTS[] = {
    {"pl/stand", 0.5f, 0.115f},
    {"pl/stand_pose", 0.5f, 0.115f},
    {"pl/run", 0.5f, 0.070f},
    {"pl/crouch", 0.5f, 0.058f},
    {"pl/crouch_up", 0.5f, 0.058f},
    {"pl/jump_up", 0.5f, 0.090f},
    {"pl/jump", 0.5f, 0.090f},
    {"pl/jump_btm", 0.5f, 0.090f},
    /* Tyakuti switches sprite rects, so the converter packs those frames on
     * a pivot-centred canvas.  Its authored pivot is the canvas centre, not
     * the bottom pivot used by the single-rect jump clips. */
    {"pl/tyakuti", 0.5f, 0.500f},
    {"pl/shot_stand", 0.5f, 0.050f},
    {"pl/shot_air", 0.5f, 0.060f},
    {"pl/attack1", 0.5f, 0.039f},
    {"pl/attack2", 0.5f, 0.039f},
    {"pl/jump_attack", 0.5f, 0.090f},
    {"pl/down", 0.5f, 0.050f},
    {"pl/down2", 0.7f, 0.050f},
    {"pl/run_attack1", 0.5f, 0.030f},
    {"pl/run_attack2", 0.5f, 0.030f},
    {"pl/saimin", 0.5f, 0.030f},
    {"pl/H_saimin", 0.5f, 0.030f},
    {"pl/red_H0", 0.5f, 0.100f},
    {"pl/red_H1", 0.5f, 0.100f},
    {"pl/red_H1_1", 0.5f, 0.100f},
    {"pl/red_H2", 0.5f, 0.100f},
    {"pl/red_H3", 0.5f, 0.100f},
    {"pl/red_H4", 0.5f, 0.100f},
    {"pl/red_H4_1", 0.5f, 0.100f},
    {"pl/red_H5", 0.5f, 0.100f},
    {"pl/red_H6", 0.5f, 0.100f},
    {"pl/red_H_loop", 0.5f, 0.100f}
};

static void player_pivot(const char *clip, float *px, float *py)
{
    *px = 0.5f;
    *py = 0.5f;
    for (int i = 0; i < (int)(sizeof(PLAYER_PIVOTS) / sizeof(PLAYER_PIVOTS[0])); i++) {
        if (strcmp(PLAYER_PIVOTS[i].clip, clip) == 0) {
            *px = PLAYER_PIVOTS[i].px;
            *py = PLAYER_PIVOTS[i].py;
            return;
        }
    }
}

/* Exact GalleryBtnView.animeDatas rows, in prefab order, with the labels
 * localized through the PC TextTable (Standing / Fuck / Face clinging...).
 * The animeName values are Animator state names; each is resolved here to the
 * actual AnimationClip name used by the packed gallery bank. */
typedef struct {
    const char *label;
    const char *clip;
    /* A few PC controller states chain several AnimationClips before their
     * held loop.  Keeping the chain here makes the gallery play the whole
     * authored capture/excretion instead of only its first 1-4 frames. */
    const char *clip2;
    const char *clip3;
    const char *clip4;
    const char *clip5;
    /* >0 repeats the first `cycle` clips forever.  Tentacle Attack's
     * controller routes attack -> stand -> stand -> attack; every other
     * chain ends on a state with no exit transition. */
    int cycle;
    /* The final state has loop=false and no exit transition (frog jump_2):
     * play it once and hold its last drawing instead of looping it. */
    int hold;
} GalleryMotion;

typedef struct {
    const char *pack;
    const GalleryMotion *motions;
    int count;
} GalleryEntry;

static const GalleryMotion MON1_MOTIONS[] = {
    {"Standing", "e1/tentacle_stand"},
    /* PC tentacle state 3 -> 8 -> 11 -> 3: attack, then the stand pose
     * twice, then attack again. */
    {"Attack", "e1/tentacle_attack", "e1/tentacle_stand", "e1/tentacle_stand",
     NULL, NULL, 3},
    {"Fuck", "e1/tentacle_loop"},
    /* State 4 -> 9 -> 10 -> 5 -> 6: orgasm_1 three times, orgasm_2, then the
     * authored orgasm_3_loop. */
    {"Ejaculation", "e1/tentacle_orgasm_1", "e1/tentacle_orgasm_1",
     "e1/tentacle_orgasm_1", "e1/tentacle_orgasm_2",
     "e1/tentacle_orgasm_3_loop"}
};
static const GalleryMotion MON2_MOTIONS[] = {
    {"Standing", "e2/frog_stand"},
    /* State 1 -> 2 (jump_2 is loop=false with no exit transition, so the
     * final pose holds instead of bouncing).  jump_3 is a separate landing
     * state the gallery row never enters. */
    {"Jump", "e2/frog_jump_1", "e2/frog_jump_2", NULL, NULL, NULL, 0, 1},
    {"Fuck", "e2/frog_sex_loop"},
    /* State 5 -> 7 -> 8 -> 6: three ejaculation passes, then sex_2. */
    {"Ejaculation", "e2/frog_ejaculation", "e2/frog_ejaculation",
     "e2/frog_ejaculation", "e2/frog_sex_2"}
};
static const GalleryMotion MON3_MOTIONS[] = {
    {"Standing", "e3/Slime_Blue_stand"},
    {"Move", "e3/Slime_Blue_attack"},
    {"Fuck", "e3/Slime_Blue_H_loop"}
};
/* Monster 4 is the Udonge / Red Slime scene (controller Udonge_RedSlime),
 * whose drawings live in the player bank as red_H*.  Its exact controller
 * transitions are H0 -> H1, H1_1 -> H2, H4 -> H4_1 -> H5, with H1/H2/H3/H5/H6
 * as the loop destinations.  Each clip exits at normalized time 1.0 with a
 * zero-length transition, so the chain timing is the authored clip length. */
/* Shared State_Pl_RedSlime_* boundaries.  The player state, the controller's
 * H0/H1 transition, and the gallery Play All timeline all use these, so the
 * three paths cannot drift apart again. */
#define RED_H0_END 0.24f
#define RED_FACE_END 3.0f
#define RED_INBODY_END 3.7f
#define RED_MOVE_END 8.0f
#define RED_H4_END 8.29f
#define RED_H4_1_END 9.37f
#define RED_H5_DUR 1.0f
#define RED_H6_DUR 3.0f
static const GalleryMotion MON4_MOTIONS[] = {
    /* Gallery Play("H0") uses the PC controller: H0 exits to H1 after one
     * 0.24 s pass, and H1 has no exit transition, so it settles into H1's
     * 0.32 s loop.  The player state stays in Face for 3 s while this runs. */
    {"Face clinging", "pl/red_H0", "pl/red_H1"},
    {"Intrusion", "pl/red_H1_1", "pl/red_H2"},
    {"Move", "pl/red_H3"},
    {"Excretion", "pl/red_H4", "pl/red_H4_1", "pl/red_H5"},
    {"Post-excretion standby", "pl/red_H6"}
};
static const GalleryMotion MON5_MOTIONS[] = {
    {"Standing", "e10/WhiteMon_wait"},
    /* State 1 -> 0: the shot returns to the wait loop. */
    {"Shooting", "e10/WhiteMon_shot", "e10/WhiteMon_wait"},
    {"Fuck", "e10/WhiteMon_Fuck"}
};
static const GalleryMotion MON6_MOTIONS[] = {
    {"Standing", "e11/spider_wait"},
    {"Move", "e11/spider_walk"},
    {"Fuck", "e11/spider_sex1"},
    {"Fuck", "e11/spider_sex2"},
    /* State 4 -> 5: syasei2 is a real authored clip, not a duplicate of
     * syasei1 (8 frames at 12.5 fps). */
    {"Ejaculation", "e11/spider_syasei1", "e11/spider_syasei2"}
};
static const GalleryMotion MON7_MOTIONS[] = {
    {"Standing", "e12/boss_2_N"},
    {"Capture attack", "e12/boss_2_yobi_hobaku",
     "e12/boss_2_yobi_hobaku", "e12/boss_2_yobi_hobaku",
     "e12/boss_2_A3"},
    {"Capture & Fuck", "e12/boss_2_h_success", "e12/boss_2_h_H"},
    {"Ejaculation", "e12/boss_2_h_syasei"}
};
static const GalleryMotion MON8_MOTIONS[] = {
    {"Back1", "e13/udonge_enemy_H1"},
    {"Back2", "e13/udonge_enemy_H1_1"},
    /* State 7 -> 22 -> 23 -> 8: H1_2 three times, then H1_3. */
    {"Back: Ejaculation", "e13/udonge_enemy_H1_2", "e13/udonge_enemy_H1_2",
     "e13/udonge_enemy_H1_2", "e13/udonge_enemy_H1_3"},
    {"Fellation", "e13/udonge_enemy_H6"},
    {"Fellation: Ejaculation", "e13/udonge_enemy_H6_1"},
    {"Missionary", "e13/udonge_enemy_H4"},
    {"Missionary Ejaculation", "e13/udonge_enemy_H4_1"},
    {"Standing Missionary", "e13/udonge_enemy_H2"},
    {"Standing Missionary Ej", "e13/udonge_enemy_H2_1"},
    {"Handjob", "e13/udonge_enemy_H3"},
    /* State 13 -> 14 -> 15: H3_1, H3_2, then H3_3. */
    {"Handjob Ejaculation", "e13/udonge_enemy_H3_1",
     "e13/udonge_enemy_H3_2", "e13/udonge_enemy_H3_3"},
    {"3P", "e13/udonge_enemy_H5"},
    {"3P Ejaculation", "e13/udonge_enemy_H5_1"}
};
static const GalleryMotion MON9_MOTIONS[] = {
    /* TextTable row for Enemy9 is "Hypnosis Mode" (Tatie's own row is just
     * "Hypnosis").  Keeping both labels distinct is the PC text. */
    {"Hypnosis Mode", "pl/H_saimin"}
};
static const GalleryMotion TATIE_MOTIONS[] = {
    {"Standing", "tatie/stand"},
    {"Standing(70%)", "tatie/stand_70"},
    {"Standing(40%)", "tatie/stand_40"},
    {"Hypnosis", "tatie/saimin"},
    {"Damage", "tatie/damage"}
};

static const GalleryEntry GALLERY_MONSTERS[GALLERY_MONSTER_COUNT] = {
    {"e1", MON1_MOTIONS, (int)(sizeof(MON1_MOTIONS) / sizeof(MON1_MOTIONS[0]))},
    {"e2", MON2_MOTIONS, (int)(sizeof(MON2_MOTIONS) / sizeof(MON2_MOTIONS[0]))},
    {"e3", MON3_MOTIONS, (int)(sizeof(MON3_MOTIONS) / sizeof(MON3_MOTIONS[0]))},
    {"pl", MON4_MOTIONS, (int)(sizeof(MON4_MOTIONS) / sizeof(MON4_MOTIONS[0]))},
    {"e10", MON5_MOTIONS, (int)(sizeof(MON5_MOTIONS) / sizeof(MON5_MOTIONS[0]))},
    {"e11", MON6_MOTIONS, (int)(sizeof(MON6_MOTIONS) / sizeof(MON6_MOTIONS[0]))},
    {"e12", MON7_MOTIONS, (int)(sizeof(MON7_MOTIONS) / sizeof(MON7_MOTIONS[0]))},
    {"e13", MON8_MOTIONS, (int)(sizeof(MON8_MOTIONS) / sizeof(MON8_MOTIONS[0]))},
    {"pl", MON9_MOTIONS, (int)(sizeof(MON9_MOTIONS) / sizeof(MON9_MOTIONS[0]))}
};

/* Native sprite pivots for the gallery animations.  The PC viewer positions
 * the Animator transform, so the artwork has to hang off the same pivot or
 * every monster drifts against its window frame. */
typedef struct {
    const char *clip;
    float px, py;
} GalleryClipPivot;

static const GalleryClipPivot GALLERY_PIVOTS[] = {
    {"tentacle_stand", 0.62000f, 0.06000f},
    {"tentacle_attack", 0.62000f, 0.06000f},
    {"tentacle_loop", 0.62000f, 0.06000f},
    {"tentacle_orgasm_1", 0.62000f, 0.06000f},
    {"tentacle_orgasm_2", 0.62000f, 0.06000f},
    {"tentacle_orgasm_3_loop", 0.62000f, 0.06000f},
    {"frog_stand", 0.55000f, 0.13000f},
    {"frog_jump_1", 0.55000f, 0.13000f},
    {"frog_jump_2", 0.55000f, 0.13000f},
    {"frog_sex_loop", 0.55000f, 0.13000f},
    {"frog_ejaculation", 0.55000f, 0.13000f},
    {"frog_sex_2", 0.55000f, 0.13000f},
    {"Slime_Blue_stand", 0.50000f, 0.08000f},
    {"Slime_Blue_attack", 0.50000f, 0.08000f},
    {"Slime_Blue_H_loop", 0.50000f, 0.08000f},
    {"WhiteMon_wait", 0.49750f, 0.24511f},
    {"WhiteMon_shot", 0.49750f, 0.24511f},
    {"WhiteMon_Fuck", 0.49750f, 0.24511f},
    {"spider_wait", 0.50000f, 0.11112f},
    {"spider_walk", 0.50000f, 0.11112f},
    {"spider_sex1", 0.50000f, 0.11112f},
    {"spider_sex2", 0.50000f, 0.11112f},
    {"spider_syasei1", 0.50000f, 0.11112f},
    {"spider_syasei2", 0.50000f, 0.11112f},
    {"boss_2_N", 0.50000f, 0.12000f},
    {"boss_2_yobi_hobaku", 0.50000f, 0.12000f},
    {"boss_2_A3", 0.50000f, 0.12000f},
    {"boss_2_h_success", 0.50000f, 0.12300f},
    {"boss_2_h_H", 0.50000f, 0.12300f},
    {"boss_2_h_syasei", 0.50000f, 0.12300f},
    {"udonge_enemy_H1", 0.60000f, 0.03000f},
    {"udonge_enemy_H1_1", 0.60000f, 0.03000f},
    {"udonge_enemy_H1_2", 0.60000f, 0.03000f},
    {"udonge_enemy_H1_3", 0.60000f, 0.03000f},
    {"udonge_enemy_H6", 0.60000f, 0.03000f},
    {"udonge_enemy_H6_1", 0.60000f, 0.03000f},
    {"udonge_enemy_H4", 0.60000f, 0.03000f},
    {"udonge_enemy_H4_1", 0.60000f, 0.03000f},
    {"udonge_enemy_H2", 0.60000f, 0.03000f},
    {"udonge_enemy_H2_1", 0.60000f, 0.03000f},
    {"udonge_enemy_H3", 0.60000f, 0.03000f},
    {"udonge_enemy_H3_1", 0.60000f, 0.03000f},
    {"udonge_enemy_H3_2", 0.60000f, 0.03000f},
    {"udonge_enemy_H3_3", 0.60000f, 0.03000f},
    {"udonge_enemy_H5", 0.60000f, 0.03000f},
    {"udonge_enemy_H5_1", 0.60000f, 0.03000f},
    {"red_H0", 0.50000f, 0.10000f},
    {"red_H1", 0.50000f, 0.10000f},
    {"red_H1_1", 0.50000f, 0.10000f},
    {"red_H2", 0.50000f, 0.10000f},
    {"red_H3", 0.50000f, 0.10000f},
    {"red_H4", 0.50000f, 0.10000f},
    {"red_H4_1", 0.50000f, 0.10000f},
    {"red_H5", 0.50000f, 0.10000f},
    {"red_H6", 0.50000f, 0.10000f},
    {"H_saimin", 0.50000f, 0.03000f},
    {"tatie/stand", 0.50000f, 0.21500f},
    {"tatie/stand_70", 0.50000f, 0.21500f},
    {"tatie/stand_40", 0.50000f, 0.21500f},
    {"tatie/saimin", 0.50000f, 0.21500f},
    {"tatie/damage", 0.50000f, 0.21500f}
};

typedef struct {
    const char *clip;
    int first, count;
    float fps, dur;
} GallerySegment;

/* Resolve the five optional slots once so the frame and SE walkers cannot
 * disagree about which clips are present or how long each one runs. */
static int gallery_motion_segments(const GalleryMotion *m, GallerySegment *seg)
{
    const char *clips[5] = {m->clip, m->clip2, m->clip3, m->clip4, m->clip5};
    int n = 0;
    Stage *st = gallery_actor_pack();
    for (int i = 0; i < 5 && clips[i]; i++) {
        int loop = 1;
        if (!pack_anim(st, clips[i], &seg[n].first, &seg[n].count,
                       &seg[n].fps, &loop) ||
            seg[n].count < 1 || seg[n].fps <= 0.001f)
            continue;
        seg[n].clip = clips[i];
        seg[n].dur = seg[n].count / seg[n].fps;
        if (seg[n].dur < 0.001f) seg[n].dur = 0.001f;
        n++;
    }
    return n;
}

/* Resolve the active clip of a GalleryMotion chain and the time inside it.
 * Every segment runs once and the last one holds its authored loop, matching
 * the AnimatorController transitions that all exit at normalized time 1.
 * `cycle` is the one controller that routes its final state back to the first
 * (tentacle Attack); `hold` is the one final state that is loop=false and has
 * no exit transition (frog jump_2), so it stops on its last drawing. */
static int gallery_motion_frame(const GalleryMotion *m, float t,
                                const char **active_clip,
                                float *local_time,
                                int *tex, float *w, float *h)
{
    GallerySegment seg[5];
    int n = gallery_motion_segments(m, seg);
    if (n == 0) return 0;
    Stage *st = gallery_actor_pack();
    int cyc = m->cycle;
    if (cyc > n) cyc = n;
    float at = t > 0.0f ? t : 0.0f;
    if (cyc > 0) {
        float period = 0.0f;
        for (int i = 0; i < cyc; i++) period += seg[i].dur;
        if (period < 0.001f) period = 0.001f;
        at = fmodf(at, period);
        if (at < 0.0f) at += period;
        for (int i = 0; i < cyc; i++) {
            if (i == cyc - 1 || at < seg[i].dur) {
                int idx = (int)(at * seg[i].fps);
                if (idx < 0) idx = 0;
                if (idx >= seg[i].count) idx = seg[i].count - 1;
                if (active_clip) *active_clip = seg[i].clip;
                if (local_time) *local_time = at;
                return pack_aframe(st, seg[i].first + idx, tex, w, h);
            }
            at -= seg[i].dur;
        }
    }
    for (int i = 0; i < n; i++) {
        if (i == n - 1) {
            int idx;
            if (m->hold) {
                idx = (int)(at * seg[i].fps);
            } else {
                at = fmodf(at, seg[i].dur);
                if (at < 0.0f) at += seg[i].dur;
                idx = (int)(at * seg[i].fps);
            }
            if (idx < 0) idx = 0;
            if (idx >= seg[i].count) idx = seg[i].count - 1;
            if (active_clip) *active_clip = seg[i].clip;
            if (local_time) *local_time = at;
            return pack_aframe(st, seg[i].first + idx, tex, w, h);
        }
        if (at < seg[i].dur) {
            int idx = (int)(at * seg[i].fps);
            if (idx < 0) idx = 0;
            if (idx >= seg[i].count) idx = seg[i].count - 1;
            if (active_clip) *active_clip = seg[i].clip;
            if (local_time) *local_time = at;
            return pack_aframe(st, seg[i].first + idx, tex, w, h);
        }
        at -= seg[i].dur;
    }
    return 0;
}

/* One capture sequence, replayed from the PC state machines.  Normal H-scenes
 * run 1200 authored frames at 60 fps: 0-300f base loop, 300f double speed,
 * 450f break, 950f reset.  The state machines are the source for every branch
 * below; this is not the gallery motion-row order. */
#define GALLERY_ALL_H_300 5.0f
#define GALLERY_ALL_H_450 7.5f
#define GALLERY_ALL_H_950 15.833333f
#define GALLERY_ALL_H_END 20.0f

static int gallery_clip_sample(const char *clip, float t,
                               int *tex, float *w, float *h)
{
    Stage *st = gallery_actor_pack();
    int first = 0, count = 0, loop = 1;
    float fps = 12.0f;
    if (!pack_anim(st, clip, &first, &count, &fps, &loop)) return 0;
    if (count < 1 || fps <= 0.001f) return 0;
    float dur = (float)count / fps;
    if (dur > 0.001f) {
        t = fmodf(t, dur);
        if (t < 0.0f) t += dur;
    }
    int idx = (int)(t * fps);
    if (idx < 0) idx = 0;
    if (idx >= count) idx = count - 1;
    return pack_aframe(st, first + idx, tex, w, h);
}

/* State_Pl_RedSlime_Output holds H5 for a one-second window before H6, but
 * the authored H5 clip is 0.92 s.  Hold the final excretion pose for the
 * remaining 0.08 s.  Both the draw sample and the SE tick use this value, so
 * the Syasei cue cannot restart while the animation is holding. */
static float gallery_all_clip_time(const char *clip, float t)
{
    if (!clip || strcmp(clip, "pl/red_H5") != 0) return t;
    Stage *st = gallery_actor_pack();
    int first = 0, count = 0, loop = 1;
    float fps = 12.0f;
    if (!pack_anim(st, clip, &first, &count, &fps, &loop)) return t;
    if (count < 1 || fps <= 0.001f) return t;
    float dur = (float)count / fps;
    return t >= dur ? dur - 0.0001f : t;
}

/* Resolve the PC capture timeline for one monster.  `chain` is non-null while
 * the break state runs a controller chain; otherwise `clip`/`at` name the
 * single authored loop and its clip-local time. */
static int gallery_all_sample(int idx, float t, const GalleryMotion **chain,
                              const char **clip, float *at,
                              int *tex, float *w, float *h)
{
    *chain = NULL;
    float duration = GALLERY_ALL_H_END;
    switch (idx) {
        case 0: /* Tentacle: State_Enemy1_Fuck */
            duration = GALLERY_ALL_H_END;
            break;
        case 1: /* Frog: State_Enemy2_Fuck */
            duration = GALLERY_ALL_H_END;
            break;
        case 2: /* Blue slime: State_Enemy3_Fuck */
            duration = GALLERY_ALL_H_END;
            break;
        case 3: /* Red slime: Face, in-body, no-input Move, H4, H4_1, H5, H6 */
            duration = RED_H4_1_END + RED_H5_DUR + RED_H6_DUR;
            break;
        case 4: /* White monster: State_WhiteMon_Fuck */
            duration = GALLERY_ALL_H_END;
            break;
        case 5: /* Spider: State_Spider_Fuck */
            duration = GALLERY_ALL_H_END;
            break;
        case 6: /* Boss 2: success 0.31 s, H 0.35 s, 3 HP per H pass */
            duration = 17.685f;
            break;
        case 7: /* Fake Udonge, mode 1: State_NUdonge_Fuck */
            duration = GALLERY_ALL_H_END;
            break;
        default:
            return 0;
    }
    t = fmodf(t, duration);
    if (t < 0.0f) t += duration;

    if (idx == 0) {
        *clip = "e1/tentacle_loop";
        if (t < GALLERY_ALL_H_300) *at = t;
        else if (t < GALLERY_ALL_H_450)
            *at = GALLERY_ALL_H_300 + (t - GALLERY_ALL_H_300) * 2.0f;
        else if (t < GALLERY_ALL_H_950) {
            *chain = &MON1_MOTIONS[3];
            *at = t - GALLERY_ALL_H_450;
        } else *at = t - GALLERY_ALL_H_950;
    } else if (idx == 1) {
        *clip = "e2/frog_sex_loop";
        if (t < GALLERY_ALL_H_300) *at = t;
        else if (t < GALLERY_ALL_H_450)
            *at = GALLERY_ALL_H_300 + (t - GALLERY_ALL_H_300) * 2.0f;
        else if (t < GALLERY_ALL_H_950) {
            *chain = &MON2_MOTIONS[3];
            *at = t - GALLERY_ALL_H_450;
        } else *at = t - GALLERY_ALL_H_950;
    } else if (idx == 2) {
        *clip = "e3/Slime_Blue_H_loop";
        if (t < GALLERY_ALL_H_300) *at = t;
        else if (t < GALLERY_ALL_H_450)
            *at = GALLERY_ALL_H_300 + (t - GALLERY_ALL_H_300) * 2.0f;
        else if (t < GALLERY_ALL_H_950)
            *at = (t - GALLERY_ALL_H_450) * 0.5f;
        else *at = t - GALLERY_ALL_H_950;
    } else if (idx == 3) {
        /* The controller's H0 -> H1 transition happens 0.24 s into the 3 s
         * Face state, so H0 must not repeat for the whole three seconds.
         * Move has no directional input in the gallery, so it stays on H2;
         * H3 is only played while a direction is held. */
        if (t < RED_H0_END) { *clip = "pl/red_H0"; *at = t; }
        else if (t < RED_FACE_END) { *clip = "pl/red_H1"; *at = t - RED_H0_END; }
        else if (t < RED_INBODY_END) {
            *clip = "pl/red_H1_1";
            *at = t - RED_FACE_END;
        }
        else if (t < RED_MOVE_END) {
            *clip = "pl/red_H2";
            *at = t - RED_INBODY_END;
        }
        else if (t < RED_H4_END) { *clip = "pl/red_H4"; *at = t - RED_MOVE_END; }
        else if (t < RED_H4_1_END) {
            *clip = "pl/red_H4_1";
            *at = t - RED_H4_END;
        }
        else if (t < RED_H4_1_END + RED_H5_DUR) {
            *clip = "pl/red_H5";
            *at = t - RED_H4_1_END;
        }
        else { *clip = "pl/red_H6"; *at = t - (RED_H4_1_END + RED_H5_DUR); }
    } else if (idx == 4) {
        *clip = "e10/WhiteMon_Fuck";
        if (t < GALLERY_ALL_H_300) *at = t;
        else if (t < GALLERY_ALL_H_450)
            *at = GALLERY_ALL_H_300 + (t - GALLERY_ALL_H_300) * 2.0f;
        else if (t < GALLERY_ALL_H_950)
            *at = 10.0f + (t - GALLERY_ALL_H_450) * 0.2f;
        else *at = t - GALLERY_ALL_H_950;
    } else if (idx == 5) {
        if (t < GALLERY_ALL_H_300) { *clip = "e11/spider_sex1"; *at = t; }
        else if (t < GALLERY_ALL_H_450) {
            *clip = "e11/spider_sex1";
            *at = GALLERY_ALL_H_300 + (t - GALLERY_ALL_H_300) * 2.0f;
        } else if (t < GALLERY_ALL_H_950) {
            *clip = "e11/spider_syasei1";
            *at = t - GALLERY_ALL_H_450;
        } else { *clip = "e11/spider_sex2"; *at = t - GALLERY_ALL_H_950; }
    } else if (idx == 6) {
        /* State_Boss2_Hobaku drains 3 HP at 0.155 s, then every H clip pass:
         * 0.485 + 0.35*k.  100 HP reaches 0 on the 34th hit at 11.685 s.
         * Syasei then holds through the authored 1 s delayed game-over flag
         * plus the 5 s GameOverSceneCng cover. */
        if (t < 0.31f) { *clip = "e12/boss_2_h_success"; *at = t; }
        else if (t < 11.685f) { *clip = "e12/boss_2_h_H"; *at = t - 0.31f; }
        else { *clip = "e12/boss_2_h_syasei"; *at = t - 11.685f; }
    } else {
        if (t < GALLERY_ALL_H_300) { *clip = "e13/udonge_enemy_H1"; *at = t; }
        else if (t < GALLERY_ALL_H_450) {
            *clip = "e13/udonge_enemy_H1_1";
            *at = t - GALLERY_ALL_H_300;
        } else if (t < GALLERY_ALL_H_950) {
            *chain = &MON8_MOTIONS[2];
            *at = t - GALLERY_ALL_H_450;
        } else { *clip = "e13/udonge_enemy_H1"; *at = t - GALLERY_ALL_H_950; }
    }

    if (*chain)
        return gallery_motion_frame(*chain, *at, clip, at, tex, w, h);
    *at = gallery_all_clip_time(*clip, *at);
    return gallery_clip_sample(*clip, *at, tex, w, h);
}

static void gallery_clip_se_tick(const char *clip, float prev, float now);

static void gallery_all_se_tick(int idx, float prev, float now,
                                char *prev_clip, size_t prev_cap,
                                float *prev_at)
{
    if (now <= prev) return;
    const GalleryMotion *chain;
    const char *clip = NULL;
    float at = 0.0f;
    int tex = -1;
    float w = 0, h = 0;
    if (!gallery_all_sample(idx, now, &chain, &clip, &at, &tex, &w, &h) ||
        !clip)
        return;
    if (prev_clip[0] && strcmp(prev_clip, clip) != 0) *prev_at = 0.0f;
    gallery_clip_se_tick(clip, *prev_at, at);
    snprintf(prev_clip, prev_cap, "%s", clip);
    *prev_at = at;
}

static void gallery_clip_pivot(const char *clip, float *px, float *py)
{
    const char *base = strrchr(clip, '/');
    base = base ? base + 1 : clip;
    *px = 0.5f;
    *py = 0.5f;
    for (int i = 0; i < (int)(sizeof(GALLERY_PIVOTS) / sizeof(GALLERY_PIVOTS[0])); i++) {
        /* Most entries in the table are base names; Tatie's are full pack
         * names, so accept either spelling. */
        if (strcmp(GALLERY_PIVOTS[i].clip, clip) == 0 ||
            strcmp(GALLERY_PIVOTS[i].clip, base) == 0) {
            *px = GALLERY_PIVOTS[i].px;
            *py = GALLERY_PIVOTS[i].py;
            return;
        }
    }
}

static void enter_gallery_ex(int from_title)
{
    free_gallery_anim();
    /* The stage keeps roughly 50 MB resident.  GallarySceneBase has its own
     * actor bank and the loss-scene gallery can open a 45 MB animated Tatie
     * pack, so release the stage before loading gallery art.  This also
     * covers entering from Stage Select after a clear, where the stage is
     * still resident. */
    if (G.h_loaded) { pack_stream_close(&G.hstage); G.h_loaded = 0; }
    if (G.go_loaded) { pack_stream_close(&G.go_stage); G.go_loaded = 0; }
    release_stage_art();
    reload_actor_pack();
    load_gallery_assets();
    G.state = ST_GALLERY;
    G.gallery_from_title = from_title ? 1 : 0;
    /* GallarySceneBase.In: FadeOut(1f), a one-second reveal from black. */
    G.fade_state = 2;
    G.fade_t = 0.0f;
    G.fade_dur = 1.0f;
    /* GallarySceneBase only instantiates entries whose openClearNo <=
     * ClearStageId; the first instantiated button is the initial selection. */
    G.gallery_sel = gallery_first_visible();
    G.gallery_view = 0;
    G.gallery_kind = 0;
    G.gallery_page = 0;
    G.gallery_motion = 0;
    G.gallery_scroll = 0;
    G.gallery_scale = 100;
    G.gallery_anim_y = 371;
    G.gallery_all_focus = 0;
    G.gallery_play_all = 0;
    G.gallery_all_t = 0.0f;
    G.gallery_all_se_t = 0.0f;
    G.gallery_all_se_clip[0] = 0;
    G.gallery_oped_stage = 0;
    G.gallery_oped_t = 0.0f;
    G.gallery_oped_fade_a = 1.0f;
    G.gallery_oped_all = 0;
    G.gallery_lock = 0;
    G.gallery_gameover = 0;
    G.gallery_mon_clip = 0;
    G.gallery_mon_t = 0.0f;
    G.gallery_mon_prev_side = 0;
    G.prev_left = G.prev_right = 0;
    G.prev_all_open = 0;
    G.title_prev_right = 0;
    /* PC GallarySceneBase plays Audio/BGM/Stage_1, not StageSelect. */
    audio_play_bgm("Stage_1");
}

/* Default entry is from Stage Select.  The title menu uses the _ex form so
 * Circle can return to the screen that actually opened the gallery. */
static void enter_gallery(void)
{
    release_stage_art();
    restore_ui_after_stage();
    enter_gallery_ex(0);
}

static void update_story(const Input *in, float dt)
{
    const char *text = G.story_page ? G.story_text2 : G.story_text;
    G.story_t += dt;
    size_t n = strlen(text);
    int shown = oped_typewriter(G.story_t, (int)n);
    /* The same Cross press that opened the prologue can stay held for several
     * frames; wait for release so page one is never skipped. */
    if (G.story_lock) {
        if (!in->jump_pressed) G.story_lock = 0;
        return;
    }
            if (in->back_pressed) {
        leave_story();
        return;
    }
    if (!in->jump_pressed && !in->submit_pressed) return;

    if (shown < (int)n) {
        /* First confirm reveals the whole paragraph, as in the PC scene. */
        G.story_t = 1.0f + (float)n / 20.0f + 0.1f;
        return;
    }
    if (G.story_page == 0 && G.story_text2[0]) {
        /* OP page 2: OP_2 is the cave interior drawing, not the stage scene. */
        G.story_page = 1;
        G.story_lock = 1;
        G.story_t = 0;
        return;
    }
    leave_story();
}

/* The PC save's ClearStageId advances after a boss scene, not after the
 * normal stage.  Stage 1 is always present; stage 2 appears after Boss 1 and
 * stage 3 after Boss 2.  The boss scenes themselves are continuations of the
 * normal stage, exactly as SceneMoveView routes them on PC. */
static int available_stages(void)
{
    if (G.cleared & (1 << 4)) return 3;
    if (G.cleared & (1 << 3)) return 2;
    return 1;
}

static int unlocked(int idx)
{
    switch (idx) {
        case 0: return 1;
        case 1: return (G.cleared & (1 << 3)) != 0;
        case 2: return (G.cleared & (1 << 4)) != 0;
        default: return 0;
    }
}

static int overlaps(float ax, float ay, float ahw, float ahh,
                    float bx, float by, float bhw, float bhh)
{
    return fabsf(ax - bx) < (ahw + bhw) && fabsf(ay - by) < (ahh + bhh);
}

/* UdongeAttack is a 0.5-radius CircleCollider2D; testing it as a square let
 * diagonal swings hit empty corners.  Closest point on the target AABB. */
static int overlaps_circle(float cx, float cy, float r,
                           float bx, float by, float bhw, float bhh)
{
    float nx = cx < bx - bhw ? bx - bhw : (cx > bx + bhw ? bx + bhw : cx);
    float ny = cy < by - bhh ? by - bhh : (cy > by + bhh ? by + bhh : cy);
    float dx = cx - nx, dy = cy - ny;
    return dx * dx + dy * dy <= r * r;
}

static void set_toast(const char *msg)
{
    snprintf(G.toast, sizeof(G.toast), "%s", msg);
    G.toast_t = 2.2f;
}

/* Authored boss_2 clip lengths, and the shot times shared by the state
 * machine and its draw selection.  The packed actor bank resamples each
 * controller clip uniformly, so its shot drawings start at 0.454 s (boss_2
 * 8), 0.540 s (boss_2 15) and 0.390 s (boss_2 21); fire when the rendered
 * shot pose actually begins, because PC tests SpriteRenderer.sprite. */
static const float BOSS2_A_LEN[3] = { 1.06f, 1.26f, 1.17f };   /* A1 A2 A3 */
static const float BOSS2_A_SHOT[3] = { 0.454f, 0.540f, 0.390f }; /* boss_2 8/15/21 */
static const float BOSS2_A_DX[3] = { 1.467f, 1.330f, 1.467f }; /* Atk1..3Point */
static const float BOSS2_A_DY[3] = { 0.990f, 1.520f, 0.486f };

/* State_Boss2_NearAttack plays "yobi_hobaku"; the boss_2 controller chains
 * "yobi_hobaku" -> "yobi_hobaku 0" -> "yobi_hobaku 0 0" at exit time 1.0
 * with duration 0, then enters A3.  The yobi clip stops at 0.24 s and loops,
 * so the windup is 3 x 0.24 s.  A3 keys its shot sprite (boss_2 21, the
 * third Boss2View shot sprite) at 0.39 s; the state ends at A3's stop. */
#define BOSS2_NEAR_SWITCH 0.72f   /* 3 x 0.24 s yobi_hobaku loops */
#define BOSS2_NEAR_SHOT   (BOSS2_NEAR_SWITCH + 0.39f)

#define BOSS2_J_LEN    0.99f
#define BOSS2_J_KEY    0.49f   /* boss_2 3, the jump sprite */
#define BOSS2_DOMOVE   0.20f   /* Jump DOMove duration */
#define BOSS2_TYAK_LEN 0.40f

/* State_Boss2_* ids stored in ai_state.  Keep the existing numbers (2 is
 * unused by this prefab); update_enemy and enemy_anim_clip share them. */
enum {
    BOSS2_WAIT = 0,
    BOSS2_ATTACK = 1,
    /* Capture also parks ai_state at 3; enemy_anim_clip overrides. */
    BOSS2_JUMP = 3,
    BOSS2_FALL = 4,
    BOSS2_MOVE = 5,
    BOSS2_NEAR = 6
};

static void boss2_enter_wait(Enemy *e, int frames, int jump)
{
    e->ai_state = BOSS2_WAIT;
    e->wait_frames = frames;
    e->wait_jump = jump;
    e->ai_t = 0.0f;
}

static void boss2_enter_move(Enemy *e)
{
    e->ai_state = BOSS2_MOVE;
    e->move_phase = 0;
    e->ai_t = 0.0f;
    e->jump_frames = 0;
    e->vx = e->vy = 0.0f;
}

static void boss2_enter_jump(Enemy *e)
{
    e->ai_state = BOSS2_JUMP;
    e->ai_t = 0.0f;
    e->move_phase = 0;
    e->vx = e->vy = 0.0f;
}

static void boss2_enter_near(Enemy *e)
{
    e->ai_state = BOSS2_NEAR;
    e->ai_t = 0.0f;
    e->boss2_shot = 0;
}

static void boss2_enter_attack(Enemy *e)
{
    e->ai_state = BOSS2_ATTACK;
    e->ai_t = 0.0f;
    e->spawn_cd = 0;
    e->phase = rand() % 3;
    e->boss2_shot = 0;
}

/* Boss2HobakuBullet.Initialize: transform.DOScale(2, 0.3).onComplete ->
 * DOScale(0, 0.2) -> Release.  DOTween's default ease (OutQuad) applies to
 * both steps.  The authored PolygonCollider2D is +-0.525. */
static float boss2_hobaku_scale(float age)
{
    if (age < 0.3f) {
        float u = age / 0.3f;
        return 2.0f * (1.0f - (1.0f - u) * (1.0f - u));
    }
    if (age < 0.5f) {
        float u = (age - 0.3f) / 0.2f;
        return 2.0f * (1.0f - u) * (1.0f - u);
    }
    return 0.0f;
}

static void spawn_bullet_ex(float x, float y, float vx, float vy, int friendly, int dmg,
                            int kind, float gravity, int owner)
{
    /* A capture compacts the bullet list while update_bullets still owns the
     * current shot.  Never let a negative count write before the array. */
    if (G.nbullets < 0) G.nbullets = 0;
    if (G.nbullets >= MAX_BULLETS) return;
    Bullet *b = &G.bullets[G.nbullets++];
    b->x = x; b->y = y; b->vx = vx; b->vy = vy;
    b->dir = vx < 0.0f ? -1 : 1;
    b->owner = owner;
    /* Player UdongeBullet keeps the authored 4 u/s for its whole life
     * (requested slowdown removal) and lives 4.0 s.  BomBulletView has no
     * authored lifetime and is released only by a hit. */
    b->life = (kind == 7) ? 99.0f : (kind == 4) ? 0.5f :
              (friendly ? 4.0f : 3.0f);
    /* UdongeBullet's BoxCollider2D is 0.14x0.33, not a point.  The old
     * square .07 half-extent made every standing shot slip vertically past
     * Enemy7's .461-tall cores. */
    b->hit_hw = (kind == 7) ? 0.2808f : (kind == 4) ? 0.0f : 0.07f;
    b->hit_hh = (kind == 7) ? 0.2808f : (kind == 4) ? 0.0f :
                (friendly ? 0.165f : 0.07f);
    b->age = 0.0f;
    b->landed = 0;
    b->land_t = 0.0f;
    b->hit_ox = b->hit_oy = 0.0f;
    b->player_touch = 0;
    b->friendly = friendly;
    b->dmg = dmg;
    b->kind = kind;
    b->gravity = gravity;
    b->grav_delay = (kind == 5 && !friendly) ? 1.0f : 0.0f;
    if (friendly && kind == 0) {
        /* 70% of the 960 px view is 672 px = 6.72 world units.  At the PC's
         * authored 4 u/s that is reached after 1.68 s; only then does the
         * shot start to drop. */
        b->gravity = 1.2f;
        b->grav_delay = 6.72f / 4.0f;
    }
}

static void spawn_bullet(float x, float y, float vx, float vy, int friendly, int dmg)
{
    spawn_bullet_ex(x, y, vx, vy, friendly, dmg, friendly ? 0 : 1, 0.0f, -1);
}

/* The actor bank is globally scaled down to fit Vita memory.  PC draws each
 * enemy SpriteRenderer at its full authored sprite rect, so recover that rect
 * from the stage's char entry and scale the downscaled animation canvas back
 * up.  Without this every enemy rendered at ~56% of its PC size. */
static void enemy_fit_art(Enemy *e)
{
    e->art_sx = e->art_sy = 1.0f;
    e->art_pack = enemy_pack(e);
    if (e->id == 4) {
        /* Boss1's SpriteRenderer is the native 186x206 boss_1_mouth rect at
         * 100 PPU.  char4 is only the trimmed 155x139 stage preview, so the
         * generic trim-fit shrank the actual boss by roughly a third. */
        e->w = 1.86f;
        e->h = 2.06f;
        int btex = -1;
        float bw = 0, bh = 0;
        if (enemy_frame(e, "e4/base", 0, &btex, &bw, &bh) &&
            bw > 0.01f && bh > 0.01f) {
            e->art_sx = e->w / bw;
            e->art_sy = e->h / bh;
        }
        return;
    }
    if (e->id == 41) {
        /* Boss1Arm's authored boss1_tentacle sprite is 129x224 at 100 PPU,
         * pivot (0.5, 0.14); e41/base is the packed 36x63 atlas frame. */
        e->w = 1.29f;
        e->h = 2.24f;
        int btex = -1;
        float bw = 0, bh = 0;
        if (enemy_frame(e, "e41/base", 0, &btex, &bw, &bh) &&
            bw > 0.01f && bh > 0.01f) {
            e->art_sx = e->w / bw;
            e->art_sy = e->h / bh;
        }
        return;
    }
    if (e->id == 7) return;
    if (e->id == 15) {
        /* EmSpiderWebView draws the authored spiderweb_N sprite at its full
         * 100 PPU rect, but the prefab's solid body is the shared 3.32x2.69
         * barrier (EnemyData 15).  Keep that authored collision box while
         * drawing each of the three variant sprites at native size. */
        e->w = 3.32f;
        e->h = 2.69f;
        e->art_sx = 1.0f;
        e->art_sy = 1.0f;
        return;
    }
    if (e->id == 6) {
        /* PC prefab Enemy6_ワーム sprite `leech 14` is a 245x276 rect at
         * 100 PPU, the same authored 2.45x2.76 world size as the nest.  The
         * old 0.72x0.82 guess made the rolling worms less than a third of
         * their PC size. */
        e->w = 2.45f;
        e->h = 2.76f;
        int wtex = -1;
        float ww = 0, wh = 0;
        if (enemy_frame(e, "e5/leech_walk", 0, &wtex, &ww, &wh) &&
            ww > 0.01f && wh > 0.01f) {
            e->art_sx = e->w / ww;
            e->art_sy = e->h / wh;
        }
        return;
    }
    char key[32];
    snprintf(key, sizeof(key), "e%d/base", e->id);
    int btex = -1;
    float bw = 0, bh = 0;
    if (!enemy_frame(e, key, 0, &btex, &bw, &bh) || bw < 0.01f || bh < 0.01f)
        return;
    int ctex = -1;
    float cw = 0, ch = 0;
    if (!pack_char(&G.stage, e->id, &ctex, &cw, &ch) || cw < 0.01f || ch < 0.01f)
        return;
    e->art_sx = cw / bw;
    e->art_sy = ch / bh;
}

/* The first play frame after a stage load otherwise pays the renderer's
 * first-draw setup for the new stage textures and for its largest command
 * buffer: one 8 ms frame (work=8.00, se_new=0, npc_loads=0) followed by the
 * usual 1.3-1.5 ms frames.  Run that whole play draw while the load screen is
 * still up, then repaint the screen the load is covering in the same presented
 * frame, so the transition is pixel-identical and the first playable frame
 * costs what every other one does. */
static void stage_warmup_present(void)
{
    if (!G.loaded) return;
    int real_state = G.state;
#ifdef UDONGE_PREVIEW
    unsigned int t0 = sceKernelGetProcessTimeLow();
#endif
    G.state = ST_PLAY;
    /* game_draw() draws the play frame, then repaints this state over it.  A
     * streaming state (the capture escape's failed-reload path) is not
     * repainted: draw_red_h() would reload its released player sheets, ~1 s
     * and 12 MiB, and that path is already heading for the play frame drawn
     * here. */
    G.warm_repaint_state = (real_state == ST_H) ? -1 : real_state;
    game_draw();
    G.state = real_state;
#ifdef UDONGE_PREVIEW
    npc_diag("load warm-up: play frame %.2f ms",
             (double)(sceKernelGetProcessTimeLow() - t0) / 1000.0);
#endif
}

/* The Stage 2 boss room must contain one giant spider.  A repeated stage
 * spawn or a trigger overlap must not leave a second id-12 boss active in the
 * arena or in its capture, so keep the first slot and retire extras before
 * any boss-intro activation runs. */
static void stage_dedupe_boss12(int idx)
{
    int boss12 = -1;
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->id != 12) continue;
        if (boss12 < 0) { boss12 = i; continue; }
        e->active = 0;
        e->dead = 1;
        e->death_t = 0.0f;
        e->boss = 0;
        npc_diag("stage %d: duplicate boss 12 removed slot=%d", idx, i);
    }
}

static void load_stage(int idx)
{
    int reuse_stage = g_reuse_stage_on_load && G.loaded && G.stage_index == idx;
    g_reuse_stage_on_load = 0;
    /* The SEs gameplay plays most often.  Decoding them here (once per session)
     * keeps shots, footsteps, jumps and enemy cries off the memory card while
     * the player is moving.  The boot worker fills the rest while the
     * splash/title is up, so this list only orders the cache and keeps the
     * first stage load short if the worker has not finished. */
    static const char *const hot_se[] = {
        "N_Shot_S", "N_Shot", "ShotHit", "red_bullet_impact", "AtackSE",
        "Dmg", "Fot_Step", "Jamp_01", "Jamp_Tyakuti", "Kutyu_0",
        "Kutyu_1", "Kutyu_2", "Kutyu_3", "Kutyu_4", "Kutyu_5",
        "Kutyu_6", "Kutyu_7", "Kutyu_8", "Bomm", "Bom_Big", "GusBom",
        "Gus", "Brake", "cobweb_break", "ItemGet", "HPRec", "Syasei_0",
        "2boss_jamp", "2boss_landing",
    };
    /* The menu art goes before the stage pack, not after: the pool has to
     * hold the stage and every native monster bank together.  vitaGL returns
     * deleted textures to the pool on a swap, so flush once while the scene
     * transition is still covered. */
    trim_ui_for_stage();
    /* Make room only when the incoming pack actually needs it.  Measured largest
     * sheet per pack: stage1 5.41 MiB, stage3 7.91 MiB, boss3 7.91 MiB (all load
     * with the effect sheets resident), stage2 10.34 MiB (needs the room).  The
     * 8 MiB gate separates the one pack that fails from the ones that do not, so
     * approved Stage 1/3 loads keep their behaviour.  load_stage() reloads at the
     * end what it freed. */
    if (!reuse_stage &&
        pack_largest_sheet_bytes(stage_file(idx)) >= 8u * 1024u * 1024u)
        ui_effects_release();
    /* Restart and stage-to-stage transitions reuse load_stage() without going
     * through release_stage_art().  Drop the previous stage's native banks
     * before the new stage is uploaded, or the pool holds both sets at
     * once and a later bank can fail to load. */
    free_stage_npcs();
    char tag[32];
    snprintf(tag, sizeof(tag), "load_stage %d start", idx);
    npc_diag_mem(tag);
    memset(G.damage_numbers, 0, sizeof(G.damage_numbers));
    npc_diag("load_stage %d: releasing old stage", idx);
    if (G.loaded && !reuse_stage) { pack_free(&G.stage); G.loaded = 0; }
    clip_lookup_clear();
    npc_diag("load_stage %d: old stage released", idx);
    if (G.h_loaded) { pack_stream_close(&G.hstage); G.h_loaded = 0; }
    G.h_last_tex = 0;
    G.h_last_w = G.h_last_h = 0;
    G.h_active = 0;
    G.fake_h_cam = 0;
    G.h_pending = 0;
    G.h_world = 0;
    G.h_enemy = -1;
    G.h_enemy_id = 0;
    G.h_zoom_t = 0.0f;
    G.h_anim_t = 0.0f;
    G.h_fake_mode = 0;
    G.h_fake_stage = 0;
    G.fake_h_count = 0;
    if (G.hfake_loaded) { pack_stream_close(&G.hfake); G.hfake_loaded = 0; }
    /* Flush deleted menu art, the old stage and the old NPC banks together so
     * vitaGL can reuse those blocks for the incoming stage.  When the caller
     * has already raised a full cover (the stage-select start, the game-over
     * continue and the stage-to-stage move), paint it black before the
     * blocking pack load: otherwise the last presented frame stays on screen
     * for the whole load and the player sees the stage-select hub ghosted
     * behind it. */
    if (G.fade_state == 1 && G.fade_t >= G.fade_dur - 0.001f) {
        gfx_frame_begin();
        gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
    }
    vglSwapBuffers(GL_TRUE);
    npc_diag_mem("after delete flush");
    npc_diag("load_stage %d: delete flush done, loading pack", idx);
    unsigned int t_pack = sceKernelGetProcessTimeLow();
    int stage_loaded = 1;
    if (reuse_stage) {
        npc_diag("load_stage %d: reusing resident stage", idx);
    } else {
        pack_set_diag(1);
        stage_loaded = pack_load(&G.stage, stage_file(idx));
        pack_set_diag(0);
    }
    npc_diag("load_stage %d: pack load %u ms", idx,
             (sceKernelGetProcessTimeLow() - t_pack) / 1000);
    if (!stage_loaded) {
        dbg_log("stage %d pack_load FAILED", idx);
        npc_diag_mem("load_stage FAILED");
        restore_ui_after_stage();
        G.no_data_reason = NO_DATA_PACK;
        G.state = ST_NO_DATA;
        /* Whatever transition asked for this load may have left a black fade
         * cover in place; clear it so the popup is visible immediately. */
        G.fade_state = 0;
        G.fade_t = 0.0f;
        G.fade_dur = 0.0f;
        G.fade_pending = 0;
        return;
    }
    dbg_log("stage %d loaded grid=%dx%d cell=%.3f owseg=%d ntex=%d", idx,
            G.stage.gw, G.stage.gh, G.stage.cell, G.stage.noneway_seg,
            G.stage.ntex);
#if UDONGE_PREVIEW == 20 || UDONGE_PREVIEW == 21
    for (int i = 0; i < G.stage.noneway_seg; i++) {
        const float *v = G.stage.oneway_seg + i * 4;
        if (v[0] > 63.0f && v[0] < 69.0f)
            dbg_log("owseg %d: %.3f %.3f -> %.3f %.3f", i, v[0], v[1], v[2], v[3]);
    }
#endif
    G.loaded = 1;
    G.hud_canvas_alpha = 1.0f;
    G.hud_fade_start = 1.0f;
    G.hud_fade_target = 1.0f;
    G.hud_fade_t = 1.0f;
    G.hud_trigger_inside = 0;
    /* Every PC stage texture serializes TextureSettings.m_FilterMode = 0
     * (Point).  These sheets are already packed at their authored pixel
     * dimensions; bilinear filtering was the source of the soft/blurry cave
     * background, especially on Stage 2's 4500x900 layers. */
    npc_diag("load_stage %d: pack loaded ntex=%d", idx, G.stage.ntex);
    if (!reuse_stage) pack_set_pixel_perfect(&G.stage);
    G.stage_index = idx;
    /* Stage load is already a blocking screen, so turn the first play of every
     * gameplay sound into a RAM read here instead of a mid-fight hitch. */
    audio_preload_se(hot_se, (int)(sizeof(hot_se) / sizeof(hot_se[0])));
    /* The boot worker normally finished this during the splash/title.  Waiting
     * here only covers a slow card; a first-use decode costs up to 116 ms and
     * would land on a gameplay frame. */
    audio_preload_se_all();
    npc_diag("load_stage %d: se preload done", idx);
    npc_diag("stage %d loaded", idx);
    npc_diag_mem("after stage load");
    npc_diag("stage %d: spawn pass begins nspawns=%d", idx, G.stage.nspawns);
    if (idx >= 3) audio_fade_bgm(1.0f);  /* each Boss scene's In BGM.Stop fade */
    else audio_restart_bgm(STAGE_BGM[idx % 6]);
    G.nenemies = 0;
    G.nbullets = 0;
    G.nprops = 0;
    G.flash_on = 0;
    G.flash_t = 0;
    G.flash_trig = 0.0f;
    G.fake_flash_on = 0;
    G.fake_flash_t = 0;
    G.fake_flash_trig = 0.0f;
    G.redflash_pulse = 0.0f;
    G.capture_lock_t = 0.0f;
    G.orb_hit_i = 0;
    for (int i = 0; i < 4; i++) G.orb_hit_t[i] = 0.0f;
    for (int i = 0; i < POP_EFFECT_SLOTS; i++) G.pop_t[i] = 0;
    G.pop_i = 0;
    G.maxhp = g_player_hp;
    G.hp = g_player_hp;
    /* A stage spawn is not a damage respawn: PC does not blink Udonge on
     * entry.  Invulnerability frames stay for actual hits/rescues. */
    G.invuln = 0;
    G.down = 0;
    G.down_enemy = -1;
    G.down_presses = 0;
    G.down_anim = 0;
    G.damage_anim = 0;
    G.gauge_key_side = 0;
    G.gauge_last_x = LEVER_GACHA_DEFAULT_X;
    G.gauge_last_y = LEVER_GACHA_DEFAULT_Y;
    G.down_timer = 0;
    G.getup_t = 0;
    G.safe_x = G.px = G.spawn_x;
    G.safe_y = G.py = G.spawn_y;
    G.safe_t = 0;
    G.down_need = escape_press_need(g_down_count > 0 ? g_down_count : 5);
    G.down_funbari = 0;
    G.pstate = PS_STAND;
    G.pstate_t = 0;
    G.pshot_i = 0;
    G.p_muzzle_done = G.p_hit_done = 0;
    G.jump_frames = 0;
    G.jump_floor_skip = 0;
    G.damage_t = 0;
    G.saimin_t = 0;
    G.saimin_presses = 0;
    G.fake_h_count = 0;
    G.web_t = 0;
    G.web_vis_t = 0;
    G.suberu_t = 0;
    G.zamen_alpha = 0.0f;
    G.zamen_fade_t = 0.0f;
    G.p_prev_ground = 0;
    G.foot_t = 0;
    G.pvx = G.pvy = 0;
    G.crouch = 0;
    G.crouch_frames = 0;
    G.drop_t = 0.0f;
    G.prev_crouch = 0;
    G.prev_on_ground = G.on_ground;
    G.crouch_up_t = 0.0f;
    G.land_t = 0.0f;
    G.facing = 1;
    G.shoot_cd = G.melee_cd = 0;
    G.jumps = 0;
    G.on_ground = 0;
    G.boss_alive = 0;
    G.boss_state = (idx >= 3) ? 0 : 2;
    G.boss_intro_t = 0;
    G.boss_shown = 0;
    G.boss_se_played = 0;
    G.boss_path_t = 0.0f;
    G.boss_dead_t = 0.0f;
    G.boss_enemy = -1;
    G.boss_camx = G.boss_camy = 0;
    G.boss_light_x0 = G.boss_light_y0 = 0;
    G.boss_light_t = 0;
    G.boss_has_cam = 0;
    G.boss_has_trigger = 0;
    G.boss_trig_x = G.boss_trig_y = G.boss_trig_hw = G.boss_trig_hh = 0;
    G.time = 0;
    G.zamen_flame = 60;   /* PlayerStateBase._zamenFlame on scene entry */
    G.zamen_pstate = -1;
    /* A new scene builds a fresh MoveInColliderBoundaries, so its corner
     * collision flags start clear. */
    memset(G.cam_hchk, 0, sizeof(G.cam_hchk));
    memset(G.cam_vchk, 0, sizeof(G.cam_vchk));
    G.goal_x = G.stage.bounds[2] - 2.0f;
    G.goal_y = G.py;
    G.goal_hw = 0.05f;
    G.goal_hh = 10000.0f;
    G.goal_is_box = 0;
    G.spawn_x = G.stage.bounds[0] + 2.0f;
    G.spawn_y = G.stage.bounds[3] - 2.0f;

    int have_player = 0;
    for (int i = 0; i < G.stage.nspawns; i++) {
        Spawn *sp = &G.stage.spawns[i];
        /* Preview breadcrumb: the last line names the spawn whose handler
         * aborted if the spawn pass ever crashes again. */
        npc_diag("spawn %d: type=%d x=%.3f y=%.3f w=%.3f h=%.3f", i, sp->type,
                 sp->x, sp->y, sp->w, sp->h);
        if (sp->type == 0 && !have_player) {
            G.px = G.spawn_x = sp->x;
            G.py = G.spawn_y = sp->y;
            /* Stage 3's authored spawn feet are 3.7 cm below the measured
             * foreground floor at this x; lift it so she starts on the lip.
             * The player-only walkway drop is subtracted here too. */
            if (idx == 2)
                G.py = G.spawn_y = sp->y + 0.037f;
            have_player = 1;
        } else if (sp->type == 2) {
            if (!G.goal_is_box) G.goal_x = sp->x;
        } else if (sp->type == 8) {
            G.boss_camx = sp->x;
            G.boss_camy = sp->y;
            G.boss_has_cam = 1;
        } else if (sp->type == 12) {
            /* SceneMoveView: OnTriggerEnter2D against this authored box. */
            G.goal_x = sp->x;
            G.goal_y = sp->y;
            G.goal_hw = sp->w > 0.001f ? sp->w * 0.5f : 0.05f;
            G.goal_hh = sp->h > 0.001f ? sp->h * 0.5f : 10000.0f;
            G.goal_is_box = sp->w > 0.001f && sp->h > 0.001f;
        } else if (sp->type == 9 && idx >= 3) {
            /* A type-9 entry is the BossStartEvent in the boss scenes.  In
             * Stage 3 it is the Stage3BossGimmick prop, not a trigger. */
            G.boss_trig_x = sp->x;
            G.boss_trig_y = sp->y;
            G.boss_trig_hw = sp->w > 0 ? sp->w * 0.5f : 0.1f;
            G.boss_trig_hh = sp->h > 0 ? sp->h * 0.5f : 2.5f;
            G.boss_has_trigger = 1;
        } else if (sp->type == 10) {
            if (G.nprops >= MAX_PROPS) continue;
            Prop *pr = &G.props[G.nprops++];
            memset(pr, 0, sizeof(*pr));
            pr->type = 8;
            pr->active = 0;
            pr->x = sp->x;
            pr->y = sp->y;
            pr->w = sp->w;
            pr->h = sp->h;
        } else if (sp->type == 1) {
            /* PC authors this third Stage-1 tentacle (Enemy1View at
             * x=124.89) and the owner asked for it back after the earlier
             * port-only suppression; restore it like every other spawn. */
            if (G.nenemies >= MAX_ENEMIES) continue;
            const EnemyStat *st = stat_for(sp->eid);
            if (!st) continue;
            if (sp->eid == 16) continue; /* stage props */
            Enemy *e = &G.enemies[G.nenemies];
            memset(e, 0, sizeof(*e));
            if (sp->eid == 15 && sp->w >= 1.0f)
                e->variant = (int)(sp->w + 0.5f);
            e->id = sp->eid;
            e->x = sp->x;
            e->y = sp->y;
            e->maxhp = e->hp = enemy_hp_with_boss_bonus(st->hp, st->boss, sp->eid);
            if (sp->eid == 9) {
                /* Owner asked for double the authored 75 HP red slime. */
                e->maxhp *= 2;
                e->hp *= 2;
            }
            e->boss = st->boss;
            e->active = e->boss ? 0 : 1;
            e->gameover = st->gameover ? st->gameover : default_gameover_for(sp->eid);
            e->dir = (i & 1) ? 1 : -1;
            if (sp->eid == 4) e->dir = 1;   /* fixed mouth sprite orientation */
            /* Boss 3 starts at its authored localScale (+1), which is the
             * native left-facing e14 art.  dir -1 mirrors it to face right. */
            if (sp->eid == 14) e->dir = 1;
            e->home_x = sp->x;
            e->w = e->boss ? 2.2f : 0.8f;
            e->h = e->boss ? 2.4f : 0.9f;
            int ctex; float cw, ch;
            if (pack_char(&G.stage, e->id, &ctex, &cw, &ch)) {
                e->w = cw > 0.05f ? cw : e->w;
                e->h = ch > 0.05f ? ch : e->h;
            }
            if (e->id == 13) {
                /* No stage char entry for the actor-bank fake Udonge. */
                e->w = 2.42f;
                e->h = 1.52f;
            }
            if (e->id == 7) {
                /* Enemy7's body is invulnerable.  Enemy7_1 has two cores and
                 * the other two posts have one.  The owner asked for double
                 * the authored 60 HP core: 120 HP each.  Keep each core as
                 * its own target. */
                e->core_count = (fabsf(e->x - 118.370f) < 0.30f) ? 2 : 1;
                /* Enemy7_2 (the middle post) is the only prefab with
                 * coreMoveFlg set; State_Enemy7_Stand bobs its core 1. */
                e->core_move = (fabsf(e->x - 61.280f) < 0.30f);
                for (int ci = 0; ci < 2; ci++) {
                    e->core_hp[ci] = E7_CORE_HP;
                    e->core_alive[ci] = ci < e->core_count;
                }
                e->maxhp = e->hp = E7_CORE_HP * e->core_count;
                e->w = 1.42f;
                e->h = 3.95f;
                e->spawn_cd = 120;   /* Enemy7View.shotFlame */
            }
            /* Enemy5Data starts WarmOutFlame at 120; do not pop a worm on
             * the first frame the player enters the nest's search area. */
            if (e->id == 5) e->spawn_cd = 120;
            /* Enemy1 at x=-7.97 is the decorative tentacle embedded in the
             * opening rock.  PC draws it but its trigger can never reach the
             * player through the wall; keep the drawing but no AI. */
            if (e->id == 1 && e->x < -7.0f && e->x > -9.0f &&
                pack_aabb_solid(&G.stage, e->x - 0.4f, e->y - 0.4f,
                                e->x + 0.4f, e->y + 0.4f))
                e->spawn_cd = -1;
            enemy_fit_art(e);
            /* PC EmSpiderView.StartFallFlg, read from the eight authored
             * level5 spiders (build/dump_spider_fall.py):
             *   hanging: x 8.750, 16.800, 45.994, 58.170, 87.660
             *   ground:  x 61.670, 74.730, -9.150
             * The pack keeps the authored sprite centres, so match the authored
             * x.  A floor-height guess is wrong for this set: x45.994 hangs
             * below the walkway rim over the egg pit, and x87.660 rests almost
             * flush with its web.  Ground spiders enter State_Spider_wait at
             * once; hanging spiders stay on their HingeJoint2D until the
             * playerSearchFall trigger drops them.  Every small spider uses
             * the beginning spider's hop once it is on the ground; a hanging
             * spider still waits for its own drop trigger.  The two original
             * point-foot hoppers at x-9.150 and x74.730 keep variant 2. */
            if (e->id == 11) {
                static const float hang_x[] = {
                    8.750f, 16.800f, 45.994f, 58.170f, 87.660f
                };
                e->variant = 0;
                for (int hi = 0; hi < (int)(sizeof(hang_x) / sizeof(hang_x[0])); hi++) {
                    if (fabsf(e->x - hang_x[hi]) < 0.20f) {
                        e->variant = 1;
                        break;
                    }
                }
                if (fabsf(e->x - 74.730f) < 0.20f ||
                    fabsf(e->x + 9.150f) < 0.20f) e->variant = 2;
                e->spider_hop = 1;
            }
            /* The converter stores the sprite centre (from the authored
             * pivot), which is what hitboxes, AI and draw_enemies use. */
            if (e->boss) G.boss_alive = 1;
            G.nenemies++;
        } else if (sp->type >= 3 && sp->type <= 9) {
            if (G.nprops >= MAX_PROPS) continue;
            Prop *pr = &G.props[G.nprops++];
            memset(pr, 0, sizeof(*pr));
            pr->type = sp->type;
            pr->active = 1;
            pr->hp = (sp->type == 4) ? 5 : 1;
            pr->x = sp->x;
            pr->tx = sp->x;
            pr->y = sp->y;
            pr->w = sp->w;
            pr->h = sp->h;
            if (sp->type == 5 && idx == 5) {
                /* Boss 3's two PlayerSeach_Hit children are offset from the
                 * pop-point transforms: x=0.1 has offset -4.03 and x=-7.99
                 * has offset +4.0.  Both authored triggers therefore cover
                 * the arena centre.  Using the pop-point x as the trigger
                 * centre left the right point outside the boss trigger, so
                 * only one clone ever spawned. */
                if (fabsf(sp->x - BOSS3_POP_A_X) < 0.5f)
                    pr->tx = sp->x + BOSS3_POP_A_TRIGGER_DX;
                else if (fabsf(sp->x - BOSS3_POP_B_X) < 0.5f)
                    pr->tx = sp->x + BOSS3_POP_B_TRIGGER_DX;
                /* Stage 3's fifteen PlayerSeach_Hit boxes are all centred on
                 * their pop points, so tx stays sp->x there. */
            }
            if (sp->type == 4 && pr->w <= 0.01f) {
                /* Older packs omitted the authored StageWall box. */
                pr->w = 0.26354217529296875f;
                pr->h = 2.5799999237060547f;
            }
            pr->target_enemy = -1;
            if (sp->type == 9) pr->facing = 1;
            if (sp->type == 6) {
                /* The Port keeps a checkpoint's p->y at the flag base: the
                 * trigger, respawn and save-burst offsets below all assume
                 * that.  The PC SavePoint is a centre-pivot sprite whose
                 * transform sits half a sprite above this base, so
                 * draw_save_flags() draws it upward from p->y. */
                float save_floor;
                if (idx == 2) {
                    save_floor = sp->y - 0.475f;
                } else {
                    save_floor = pack_floor_top(&G.stage, sp->x - PL_HW,
                                                sp->x + PL_HW,
                                                sp->y + 1.80f, 3.00f);
                }
                if (save_floor > -10000.0f) pr->y = save_floor;
                pr->draw_y = pr->y;
                if (idx == 1) {
                    /* Stage 2's authored SavePoint is a 95x115 flag at a
                     * centre pivot.  Draw its base 0.575 under the PC centre
                     * without moving the trigger/respawn anchor. */
                    pr->draw_y = sp->y - SAVE_FLAG_HALF_H;
                }
            }
        }
    }
    if (!have_player) { G.px = G.stage.bounds[0] + 2; G.py = G.stage.bounds[3] - 2; }
    ground_static_enemies();
    if (G.checkpoint_valid && G.checkpoint_stage == idx) {
        G.px = G.checkpoint_x;
        G.py = G.checkpoint_y;
        G.spawn_x = G.checkpoint_x;
        G.spawn_y = G.checkpoint_y;
        /* GameSceneBase destroys the SavePointView object when a scene starts
         * on its saved position; it must not be collectable or drawn again. */
        for (int i = 0; i < G.nprops; i++) {
            Prop *p = &G.props[i];
            if (p->type == 6 && fabsf(p->x - G.checkpoint_x) < 0.75f &&
                fabsf(p->y - (G.checkpoint_y - PL_HH)) < 0.75f)
                p->active = 0;
        }
    }
    /* Boss2's authored spawn is 0.65 above the tunnel floor and its sprite
     * centre leaves the body box touching the ceiling; dropping vertically
     * first clears that overlap, so the player does not slide a unit right at
     * scene start.  The boss-scene probe starts 0.02 above the feet so the
     * floor cell itself does not count as a side obstruction; the horizontal
     * pass still handles a genuine ledge. */
    if (idx >= 3) settle_player_on_floor(2.5f, 0.05f);
    /* Some PC spawn points sit flush against the opening ledge; depenetrate
     * horizontally so the first move is not rejected for the whole level. */
    for (int dpi = 0; dpi < 50 &&
         pack_aabb_solid(&G.stage, G.px - PL_HW,
                         G.py - PL_HH + (idx >= 3 ? 0.02f : 0.0f),
                         G.px + PL_HW, G.py + PL_HH); dpi++) {
        G.px += 0.02f;
    }
    /* Stage 3's authored spawn already rests on its floor, and its dense
     * 10018x3092 grid makes the foreground settle query unreliable during
     * load; keep the serialized spawn instead of querying it. */
    if (idx != 2) settle_player_on_floor(2.5f, 0.05f);
    else G.on_ground = 1;
    /* The spawn settle is not a landing.  Leave the previous frame's
     * airborne state in place and the first update sees a false ground
     * transition, plays the Tyakuti animation and fires its landing sound.
     * PC enters Stand directly at the authored spawn point. */
    G.prev_on_ground = G.on_ground;
    G.p_prev_ground = G.on_ground;
    G.land_t = 0.0f;
    G.jumps = 0;
    G.safe_x = G.px;
    G.safe_y = G.py;
    G.safe_t = 0;
    if (idx >= 3 && !G.boss_has_trigger) {
        /* Data from an older converter has no BossStartEvent; start the
         * fight immediately rather than leaving a dormant boss. */
        G.boss_state = 2;
        audio_restart_bgm("BossBtl");
        for (int i = 0; i < G.nenemies; i++) {
            if (G.enemies[i].boss) G.enemies[i].active = 1;
        }
    }
    G.enemies_alive = G.nenemies;
    G.prev_left = G.prev_right = 0;
    cam_room = -1;
    cam_room_wait = 0.0f;
    cam_room_bounds = 0;
    cam_room_snap = 0;
    if (idx >= 3) {
        /* Boss scene ProCamera2DRooms: one arena room, entered immediately
         * (CenterTargetOnStart / TransitionInstanlyOnStart). */
        const CamRoom *br = &BOSS_ROOMS[idx - 3];
        cam_room_bounds = 1;
        cam_room_l = br->x - br->w * 0.5f;
        cam_room_r = br->x + br->w * 0.5f;
        cam_room_b = br->y - br->h * 0.5f;
        cam_room_t = br->y + br->h * 0.5f;
    } else if (idx == 0) {
        /* Stage 1's ProCamera2DRooms has TransitionDuration=0.  Enter the
         * spawn room here, before the first update, so the camera starts at
         * the room-clamped position instead of snapping to it on frame 1. */
        int room = stage1_room_at(G.px, G.py - PL_HH);
        if (room >= 0) {
            const CamRoom *r = &STAGE1_ROOMS[room];
            cam_room = room;
            cam_room_bounds = 1;
            cam_room_l = r->x - r->w * 0.5f;
            cam_room_r = r->x + r->w * 0.5f;
            cam_room_b = r->y - r->h * 0.5f;
            cam_room_t = r->y + r->h * 0.5f;
        }
    }
    G.cam_look_x = 0.0f;
    G.cam_look_y = 0.0f;
    if (idx == 0) {
        /* Stage 1's CameraTargetView starts at the settled standing lead
         * instead of panning there after the load.  The spawn is on the
         * floor and faces right, so the settled lead is (+0.8, +0.8). */
        G.cam_look_x = (G.facing > 0) ? 0.8f : -0.8f;
        G.cam_look_y = 0.8f;
    }
    {
        float halfw = VIEW_W / (2.0f * PPU);
        float halfh = VIEW_H / (2.0f * PPU);
        float tx = G.px + G.cam_look_x;
        float ty = G.py - PL_HH + G.cam_look_y;
        /* ProCamera2D.CenterTargetOnStart centres CameraTargets[0].  In the
         * boss scenes that is the Player root (feet), not the sprite centre. */
        if (cam_room_bounds) {
            if (cam_room_r - cam_room_l > 2 * halfw)
                tx = fmaxf(cam_room_l + halfw, fminf(cam_room_r - halfw, tx));
            else
                tx = (cam_room_l + cam_room_r) * 0.5f;
            if (cam_room_t - cam_room_b > 2 * halfh)
                ty = fmaxf(cam_room_b + halfh, fminf(cam_room_t - halfh, ty));
            else
                ty = (cam_room_b + cam_room_t) * 0.5f;
        }
        /* No numeric stage-bound clamp.  The boss scenes serialize a bottom
         * boundary at -10, but their single arena room is always tighter;
         * Stage 1/2 have no numeric boundaries enabled. */
        if (G.stage_index == 2 && !G.fake_h_cam) tx += STAGE3_CAM_OFFSET_X;
        /* level5's Main Camera is authored at (-14.76, 1.26) and its
         * ProCamera2D has CenterTargetOnStart = 0, so the PC camera starts
         * there and follows the player in.  Snapping it onto the spawn
         * instead would start MoveInColliderBoundaries with its rays already
         * past the start wall (a corner probe then only sees the wall's far
         * face and can never push the camera back out). */
        if (idx == 1) {
            tx = STAGE2_CAM_START_X;
            ty = STAGE2_CAM_START_Y;
        } else if (idx == 2) {
            /* level7's ProCamera2D has CenterTargetOnStart = 0: the camera
             * starts at the authored Main Camera (-15.16, 0.37) and
             * SmoothApproach glides it onto the CameraTargetView target. */
            tx = STAGE3_CAM_START_X;
            ty = STAGE3_CAM_START_Y;
            G.cam_look_x = 0.0f;
            G.cam_look_y = 0.0f;
        }
        /* ProCamera2DGeometryBoundaries uses the scene's MapGeometry layer;
         * level3 and level7 both carry the component. */
        if (idx == 1) {
            g_cam_bound_boxes = STAGE2_CAM_BOXES;
            g_cam_bound_count = STAGE2_CAM_BOX_COUNT;
        } else if (idx == 2) {
            g_cam_bound_boxes = STAGE3_CAM_BOXES;
            g_cam_bound_count = STAGE3_CAM_BOX_COUNT;
        } else {
            g_cam_bound_boxes = NULL;
            g_cam_bound_count = 0;
        }
        G.camx = tx;
        G.camy = ty;
        G.cam_smooth_x = tx;
        G.cam_smooth_y = ty;
        G.cam_prev_tx = tx;
        G.cam_prev_ty = ty;
        /* Stage 2 and Stage 3 start at their authored camera position and
         * glide in with ProCamera2D's SmoothApproach (CenterTargetOnStart=0).
         * The boss scenes start on their target. */
        G.cam_smooth_init = (idx == 1 || idx == 2) ? 1 : 0;
        /* ProCamera2D.Start seeds previousTarget from the authored Main
         * Camera transform when CenterTargetOnStart is false.  Keep that
         * value; a synthetic hold target caused the opening freeze/jump. */
    }
    npc_diag("stage %d: spawn pass done enemies=%d props=%d", idx,
             G.nenemies, G.nprops);
    stage_dedupe_boss12(idx);
    /* All scenery and spawns are final here; open every native monster bank
     * once so nothing is uploaded during movement. */
    preload_stage_npcs();
    npc_diag("stage %d: preload done", idx);
    /* If this pack needed the effect sheets' pool space, put them back here on
     * the load screen, so their ~1 s decode never lands on a gameplay frame. */
    ui_effects_ensure();
    if (g_reload_actors_after_load) {
        g_reload_actors_after_load = 0;
        reload_actor_pack();
    }
#ifdef UDONGE_PREVIEW
    /* The whole load, including the SE decode and every bank upload, belongs to
     * the load screen; start the gameplay window here so no load cost is
     * reported as a frame spike. */
    game_perf_rebase();
#endif
    /* Warm the play draw path on the load screen so the first playable frame
     * costs the same as the rest.  UDONGE_NO_WARMUP builds the A/B baseline. */
#ifndef UDONGE_NO_WARMUP
    stage_warmup_present();
#endif
}

static void rescue_down_player(void)
{
    G.down = 0;
    G.down_enemy = -1;
    G.down_presses = 0;
    G.down_timer = 0.0f;
    G.getup_t = 0.0f;
    G.hp = 1;                 /* PC: not half health */
    G.invuln = 120;
    G.down_need += escape_press_need(10);  /* PlayerDownCountUp, exact PC value */
    G.web_t = 0;
    G.web_vis_t = 0;
    /* GamePhase's zero-gauge rescue also clears SaiminFlame; FunbariFlame is
     * a separate 300-frame red-vignette timer and deliberately survives. */
    G.saimin_t = 0;
    G.saimin_presses = 0;
    /* PC GamePhase applies PlayerJumpPre (velocity.y = 6) and enters Jump. */
    G.pstate = PS_JUMP;
    G.pstate_t = 0;
    G.pvy = JUMP_VEL;
    G.on_ground = 0;
    G.jumps = 1;
    G.jump_frames = 0;
    G.jump_floor_skip = 0;
    G.gauge_key_side = 0;
    G.down_anim = 0;
    G.damage_anim = 0;
    /* PC GamePhase's rescue clears SaiminFlame and sets MutekiFlame 120;
     * the fake clone's Dash hook only captures while SaiminFlame > 0. */
    G.capture_lock_t = 0.0f;
    set_toast("");
    /* State_Pl_Jump.OnEnter plays Jamp_01 because PlayerJumpPre sets vy=6. */
    audio_play_se("Jamp_01");
}

typedef struct {
    float t;
    unsigned char kind; /* 0 = GutyuSePlay, 1 = SyaseiSePlay */
} GameOverSeEvent;

static void gameover_play_se(int kind)
{
    if (kind == 1) {
        audio_play_se("Syasei_0");
        return;
    }
    /* EnemyView.GutyuSePlay picks one of Kutyu_1..8/0 at random. */
    int n = rand() % 9;
    char se[16];
    snprintf(se, sizeof(se), "Kutyu_%d", (n + 1) % 9);
    audio_play_se(se);
}

/* The PC GameOver scene instantiates the matching gameover prefab, whose
 * Animator loops these clips and fires EnemyView's sound events.  The Vita
 * scene shows the same result CG statically, so replay those events here. */
/* The displayed loss CG is a loop of h/base frames.  Use that exact clip
 * duration for the sound tick so each PlaySe repeats when the artwork wraps,
 * instead of maintaining a second, easily-drifted table of clip lengths. */
static float gameover_anim_period(void)
{
    PackStream *st = NULL;
    if (G.state == ST_GALLERY && G.gallery_h_loaded)
        st = &G.gallery_hstage;
    else if (G.state == ST_GAMEOVER && G.go_loaded)
        st = &G.go_stage;
    if (!st) return 0.0f;

    int first = 0, count = 0, loop = 0;
    float fps = 0.0f;
    if (!pack_stream_anim(st, "h/base", &first, &count, &fps, &loop))
        return 0.0f;
    if (!loop || count <= 0 || fps <= 0.0f)
        return 0.0f;
    return (float)count / fps;
}

static void gameover_se_tick_id(int id, float prev, float now)
{
    static const GameOverSeEvent others[] = {{0.817f, 1}};
    static const GameOverSeEvent frog[] = {{0.167f, 1}, {1.667f, 1}, {2.267f, 1}};
    static const GameOverSeEvent slime[] = {{0.200f, 0}, {0.500f, 0}};
    static const GameOverSeEvent tentacles[] = {{0.183f, 0}};
    static const GameOverSeEvent red[] = {{6.283f, 1}};
    static const GameOverSeEvent white[] = {{0.600f, 0}, {1.083f, 0}, {2.450f, 1}};
    static const GameOverSeEvent spider[] = {{0.017f, 0}};
    static const GameOverSeEvent boss2[] = {{0.300f, 0}, {0.367f, 0}};
    static const GameOverSeEvent kadasasi[] = {{0.250f, 0}};
    static const GameOverSeEvent rinkan[] = {{0.200f, 0}};
    static const GameOverSeEvent ryouana[] = {{0.200f, 0}};
    static const GameOverSeEvent boss3[] = {{0.183f, 0}, {0.600f, 0}};
    const GameOverSeEvent *ev = NULL;
    int count = 0;
    float period = gameover_anim_period();
    /* Loss scene 00 is the 21-frame gameover_others_start+loop flipbook at
     * 12 fps (1.75 s).  Its Syasei event at 0.817 s is the fluid beat, so keep
     * that exact loop even when a streamed frame is temporarily unavailable
     * and gameover_anim_period() cannot report a length. */
    if (id == 0) period = 21.0f / 12.0f;

    switch (id) {
    /* Loss scene 00 is 21 frames at 12 fps (1.75 s).  Its gallery/game-over
     * animation loops, so the single Syasei event must repeat on every pass. */
    case 0: ev = others; count = 1; break;
    case 1: ev = tentacles; count = 1; break;
    case 2: ev = frog; count = 3; break;
    case 3: ev = slime; count = 2; break;
    case 8: ev = red; count = 1; break;
    case 10: ev = white; count = 3; break;
    case 11: ev = spider; count = 1; break;
    case 12: ev = boss2; count = 2; break;
    case 13: ev = kadasasi; count = 1; break;
    case 14: ev = rinkan; count = 1; break;
    case 15: ev = ryouana; count = 1; break;
    case 16: ev = boss3; count = 2; break;
    default: return; /* enemy id 4 has no PlaySe events on its loop. */
    }

    if (period <= 0.0f) {
        for (int i = 0; i < count; i++) {
            if (prev < ev[i].t && now >= ev[i].t)
                gameover_play_se(ev[i].kind);
        }
        return;
    }

    int first = (int)(prev / period);
    int last = (int)(now / period);
    if (first < 0) first = 0;
    if (last < 0) last = 0;
    for (int loop = first; loop <= last; loop++) {
        for (int i = 0; i < count; i++) {
            float t = ev[i].t + period * (float)loop;
            if (t > prev && t <= now)
                gameover_play_se(ev[i].kind);
        }
    }
}

static void gameover_se_tick(float prev, float now)
{
    gameover_se_tick_id(G.gameover_id, prev, now);
}

/* Gallery monster clips are the same authored AnimationClips as gameplay.
 * Their PlaySe events must fire while the NPC drawing loops in the browser;
 * the old gallery only animated the sprites. */
typedef struct {
    const char *clip;
    float t;
    unsigned char kind; /* 0 = GutyuSePlay, 1 = SyaseiSePlay */
} GalleryClipSeEvent;

static const GalleryClipSeEvent gallery_clip_se_events[] = {
    {"e1/tentacle_loop", 0.083f, 0},
    {"e1/tentacle_orgasm_1", 0.083f, 1},
    {"e2/frog_sex_loop", 0.067f, 0},
    {"e2/frog_sex_2", 0.067f, 0},
    {"e2/frog_ejaculation", 0.500f, 1},
    {"e3/Slime_Blue_H_loop", 0.100f, 0},
    {"e10/WhiteMon_Fuck", 0.317f, 0},
    {"e10/WhiteMon_Fuck", 0.783f, 0},
    {"e11/spider_sex1", 0.017f, 0},
    {"e11/spider_sex2", 0.117f, 0},
    {"e11/spider_syasei1", 0.083f, 1},
    {"e12/boss_2_h_syasei", 0.133f, 1},
    /* h_H is the loop after h_success; its GutyuSePlay is easy to miss. */
    {"e12/boss_2_h_H", 0.016667f, 0},
    {"e13/udonge_enemy_H1", 0.100f, 0},
    {"e13/udonge_enemy_H1_1", 0.100f, 0},
    {"e13/udonge_enemy_H1_2", 0.117f, 1},
    {"e13/udonge_enemy_H2", 0.100f, 0},
    {"e13/udonge_enemy_H2_1", 0.100f, 1},
    {"e13/udonge_enemy_H3", 0.117f, 0},
    {"e13/udonge_enemy_H3", 0.467f, 0},
    {"e13/udonge_enemy_H3_1", 0.200f, 1},
    /* H3_1 -> H3_2 -> H3_3; H3_2 carries the second authored SyaseiSePlay. */
    {"e13/udonge_enemy_H3_2", 0.283333f, 1},
    {"e13/udonge_enemy_H4", 0.100f, 0},
    {"e13/udonge_enemy_H4_1", 0.100f, 1},
    {"e13/udonge_enemy_H5", 0.100f, 0},
    {"e13/udonge_enemy_H5_1", 0.350f, 1},
    {"e13/udonge_enemy_H6", 0.100f, 0},
    {"e13/udonge_enemy_H6_1", 0.333f, 1},
    /* Udonge's RedSlime H5 clip is part of the player gallery and carries
     * the same Syasei_0 event as its gameplay use. */
    {"pl/red_H5", 0.050f, 1}
};

/* Direct PlaySe names on the player's authored clips.  The gallery plays the
 * same AnimationClips as gameplay, so footsteps and attack voices belong
 * here too, at the PC event times. */
typedef struct {
    const char *clip;
    float t;
    const char *se;
} GalleryNamedSeEvent;

static const GalleryNamedSeEvent gallery_named_se_events[] = {
    {"pl/run", 0.250f, "Fot_Step"},
    {"pl/run", 0.583f, "Fot_Step"},
    {"pl/attack1", 0.067f, "AtackSE"},
    {"pl/attack2", 0.000f, "AtackSE"},
    {"pl/jump_attack", 0.000f, "AtackSE"}
};

/* Fire the authored events at their clip-local times, once per gallery loop.
 * G.gallery_mon_t is reset whenever LEFT/RIGHT changes the NPC clip. */
static void gallery_clip_se_tick(const char *clip, float prev, float now)
{
    if (!clip || now <= prev) return;
    Stage *st = gallery_actor_pack();
    int first = 0, count = 0, loop = 1;
    float fps = 12.0f;
    if (!pack_anim(st, clip, &first, &count, &fps, &loop) || count <= 0 || fps <= 0.0f)
        return;
    float period = (float)count / fps;
    if (period <= 0.001f) return;
    int first_loop = (int)(prev / period);
    int last_loop = loop ? (int)(now / period) : 0;
    if (first_loop < 0) first_loop = 0;
    if (last_loop < 0) last_loop = 0;
    for (int n = first_loop; n <= last_loop; n++) {
        for (int i = 0; i < (int)(sizeof(gallery_clip_se_events) /
                                  sizeof(gallery_clip_se_events[0])); i++) {
            const GalleryClipSeEvent *ev = &gallery_clip_se_events[i];
            if (strcmp(ev->clip, clip) != 0) continue;
            float t = ev->t + period * (float)n;
            if (t > prev && t <= now) gameover_play_se(ev->kind);
        }
        for (int i = 0; i < (int)(sizeof(gallery_named_se_events) /
                                  sizeof(gallery_named_se_events[0])); i++) {
            const GalleryNamedSeEvent *ev = &gallery_named_se_events[i];
            if (strcmp(ev->clip, clip) != 0) continue;
            float t = ev->t + period * (float)n;
            int at_start = (n == 0 && ev->t <= 0.0001f && prev <= 0.0f && now > 0.0f);
            if (at_start || (t > prev && t <= now)) audio_play_se(ev->se);
        }
    }
}

/* Fire the chain's authored SE events in the segment that is actually
 * playing.  Passing only the first clip skipped red_H5's Syasei event even
 * though H5 is now the visible final loop. */
static void gallery_motion_se_tick(const GalleryMotion *m, float prev, float now)
{
    if (!m || now <= prev) return;
    GallerySegment seg[5];
    int n = gallery_motion_segments(m, seg);
    if (n == 0) return;
    int cyc = m->cycle;
    if (cyc > n) cyc = n;
    if (cyc > 0) {
        float period = 0.0f;
        for (int i = 0; i < cyc; i++) period += seg[i].dur;
        if (period < 0.001f) return;
        int first_loop = (int)floorf(prev / period);
        int last_loop = (int)floorf(now / period);
        if (first_loop < 0) first_loop = 0;
        if (last_loop < 0) last_loop = 0;
        for (int l = first_loop; l <= last_loop; l++) {
            float base = (float)l * period;
            for (int i = 0; i < cyc; i++) {
                float p = prev > base ? prev - base : 0.0f;
                float q = now < base + seg[i].dur ? now - base : seg[i].dur;
                if (q > p) gallery_clip_se_tick(seg[i].clip, p, q);
                base += seg[i].dur;
            }
        }
        return;
    }
    float base = 0.0f;
    for (int i = 0; i < n; i++) {
        if (now <= base) break;
        int last = (i == n - 1);
        if (!last && prev >= base + seg[i].dur) {
            base += seg[i].dur;
            continue;
        }
        float p = prev > base ? prev - base : 0.0f;
        float q = last ? (m->hold ? fminf(now - base, seg[i].dur) : now - base)
                       : (now < base + seg[i].dur ? now - base : seg[i].dur);
        if (q > p) gallery_clip_se_tick(seg[i].clip, p, q);
        if (last) break;
        base += seg[i].dur;
    }
}

/* PC GameOverSceneCng: FadeIn(1 s), wait one second, then open the result. */
static void begin_gameover_fade(int id)
{
    if (G.fade_state) return;
    G.fade_white = 0;
    G.fade_gameover_id = id;
    G.fade_pending = 4;
    G.fade_state = 1;
    G.fade_t = 0.0f;
    G.fade_dur = 1.0f;
}

static int load_gameover_static(int id);

static void gameover_now(int id)
{
    /* The game-over result is a full-screen animated CG.  Nothing from the
     * stage is visible behind it, and the H stream is finished too, so release
     * both before opening the result.  This is the same clean-memory situation
     * the gallery loss viewer has, and it keeps the result animation and its
     * PlaySe events faithful to it. */
    release_stage_art();
    reload_actor_pack();
    /* The gallery may still be holding its own actor bank and viewer stream
     * under the now-black GameOverSceneCng cover; release them before the
     * loss CG, exactly as the earlier gallery hand-off did. */
    free_gallery_anim();
    if (G.h_loaded) { pack_stream_close(&G.hstage); G.h_loaded = 0; }
    if (G.hfake_loaded) { pack_stream_close(&G.hfake); G.hfake_loaded = 0; }
    if (G.go_loaded) { pack_stream_close(&G.go_stage); G.go_loaded = 0; }
    G.go_last_tex = 0;
    G.go_last_w = G.go_last_h = 0;
    {
        char path[256];
        snprintf(path, sizeof(path), "%s/hg/%d.udp", UDONGE_DATA_DIR, id);
        G.go_loaded = pack_stream_open(&G.go_stage, path);
    if (G.go_loaded) {
        int first = 0, count = 0, loop = 1;
        float fps = 12.0f;
        PackTexture preload;
        if (!pack_stream_anim(&G.go_stage, "h/base", &first, &count, &fps, &loop) ||
            count <= 0 || !pack_stream_frame(&G.go_stage, first, &preload)) {
            pack_stream_close(&G.go_stage);
            G.go_loaded = 0;
        } else {
            G.go_last_tex = preload.tex;
            G.go_last_w = preload.w;
            G.go_last_h = preload.h;
        }
    }
    /* Prepare the still outside the render frame if the stream is absent. */
    if (!G.go_loaded) load_gameover_static(id);
    }
    if (id == 16) {
        char path[256];
        snprintf(path, sizeof(path), "%s/h/16.udp", UDONGE_DATA_DIR);
        G.h_loaded = pack_stream_open(&G.hstage, path);
        if (G.h_loaded) G.h_id = 16;
    }
    G.h_active = 0;
    G.h_world = 0;
    G.h_enemy = -1;
    G.h_enemy_id = 0;
    G.h_zoom_t = 0.0f;
    G.h_anim_t = 0.0f;
    G.gameover_id = id;
    G.gameover_stage = G.stage_index;
    if (id >= 0 && id < 32) {
        G.fucked |= (1 << id);
        save_save();
    }
    G.sel = 0;
    G.prev_left = G.prev_right = 0;
    G.state = ST_GAMEOVER;
    G.time = 0;
    G.shake = 0.35f;
    /* GameOverSceneBase.In only starts 0_Title.  The old extra Dmg cue was
     * played here as well as by the damage that caused the scene, which made
     * the game-over audio entry differ from the gallery loss viewer. */
    audio_play_bgm("0_Title");
}

/* PC FuckStart: the enemy's authored capture state plays in the stage while a
 * second close-up camera (orthographic 1.35, target CameraPostion) is shown
 * full-screen behind the HP bar and Escape gauge.  It is not the pre-rendered
 * GameOver CG; that CG only starts after the authored fail timer.
 *
 * Enemy runtime positions are sprite centres (the packer converts the PC root
 * transform to the authored sprite centre).  CameraPostion and GagePositon are
 * authored children, not the enemy origin.  The fail delay is GamePhase's
 * shared 1,200-frame _fuckingFlame clock: tentacle/frog/slime reach it 750
 * frames after the 450-frame break; the spider raises GameOverCngFlg at 450
 * and starts Game Over after 5 s + fade. */
/* Player/FuckGagePoint serialized child.  GamePhase projects this point for
 * the red-slime H0 escape gauge; the player root flips with facing, so the
 * x offset mirrors with G.facing. */
#define RED_GAGE_X (-2.20f)
#define RED_GAGE_Y 1.51f

typedef struct {
    unsigned char world;
    float cam_x, cam_y;       /* CameraPostion relative to sprite centre */
    float gage_x, gage_y;     /* GagePositon relative to sprite centre */
    float gameover_delay;     /* fail delay after the 450-frame break */
    const char *clip_loop;    /* pre-break Fuck loop */
    const char *clip_break;   /* frame-450 orgasm/ejaculation drawing */
    float speed_break;        /* animator speed after the 450 break */
} CaptureProfile;

static const CaptureProfile g_capture_profile[16] = {
    [1]  = {1,  0.322f, -0.219f,  1.812f, 0.228f, 12.5f,
            "e1/tentacle_loop", "e1/tentacle_orgasm_1", 1.0f},
    [2]  = {1, -0.153f, -0.522f, -1.480f, 0.391f, 12.5f,
            "e2/frog_sex_loop", "e2/frog_ejaculation", 1.0f},
    [3]  = {1,  0.000f, -0.137f,  1.407f, 0.270f, 12.5f,
            "e3/Slime_Blue_H_loop", "e3/Slime_Blue_H_loop", 0.5f},
    /* EmWhiteMon (level5) sprite WhiteMon_23 251x292 pivot .497 .245, root
     * scale +-1: CameraPostion root-rel (0, .728) and GagePositon (+-1.407,
     * 1.240) in the prefab frame.  Converted to the sprite centre the port
     * draws around: (0.0063, -0.0163) and (1.4007, 0.4957); x mirrors with
     * the instance's localScale.x, i.e. e->dir.  The old values were the
     * root-relative ones, which put the camera 0.85 units too high. */
    [10] = {1,  0.0063f, -0.0163f,  1.4007f, 0.4957f,  5.0f,
            "e10/WhiteMon_Fuck", "e10/WhiteMon_Fuck", 0.2f},
    /* stage 2 boss: root 1.86,3.26; sprite 527x376 pivot .12, so CameraPostion
     * 4.093 is -0.596 from the sprite centre and GagePositon -0.974,+0.795. */
    [12] = {1,  0.000f, -0.596f, -0.974f, 0.795f,  6.0f,
            "e12/boss_2_h_H", "e12/boss_2_h_syasei", 1.0f},
    [11] = {1,  0.000f, -0.198f,  1.330f, 0.336f,  5.0f,
            "e11/spider_sex1", "e11/spider_syasei1", 2.0f},
};

/* Each capturable monster owns one authored capture/game-over scene.  This
 * table is deliberately explicit instead of deriving the scene from shared
 * EnemyData defaults: a scene can then never be reused because two monster
 * prefabs happen to carry the same fallback number. */
static int enemy_capture_scene(int id)
{
    switch (id) {
    case 1:  return 1;   /* tentacle */
    case 2:  return 2;   /* frog */
    case 3:  return 3;   /* blue slime */
    case 4:  return 4;   /* boss 1 */
    case 9:  return 8;   /* red slime (its authored scene is H8) */
    case 10: return 10;  /* white creature */
    case 11: return 11;  /* spider */
    case 12: return 12;  /* boss 2 */
    case 13: return 13;  /* fake Udonge */
    case 14: return 16;  /* boss 3 */
    default: return 0;
    }
}

static void start_world_capture(int ei);
static void start_h(int id);
static const char *enemy_anim_clip(Enemy *e, float *at);
static void draw_red_h_world(void);
static void start_fake_h(int ei, int saimin_ctx);
static void end_h_rescue(void);
static int player_in_hypnosis_cover(void);
static int boss3_flash_hits_player(const Enemy *e);
static int enemy_uses_world_capture(int id);
static float enemy_foot_offset(const Enemy *e);
static void capture_begin_ground(Enemy *e);
static void capture_settle_ground(Enemy *e, float dt);

static const CaptureProfile *capture_profile(int id)
{
    if (id <= 0 || id >= (int)(sizeof(g_capture_profile) / sizeof(g_capture_profile[0])))
        return NULL;
    return g_capture_profile[id].world ? &g_capture_profile[id] : NULL;
}

static int enemy_uses_world_capture(int id)
{
    return capture_profile(id) != NULL;
}

/* The serialized CameraPostion/GagePositon are children of the captor, so an
 * instance with localScale.x = -1 (the PC mirror the port draws as e->dir)
 * puts them at -x.  FuckStart uses the transforms themselves, so the offset
 * must mirror exactly like the sprite does. */
static void capture_camera_offset(int id, int dir, float *x, float *y)
{
    const CaptureProfile *p = capture_profile(id);
    *x = (p ? p->cam_x : 0.322f) * (dir < 0 ? -1.0f : 1.0f);
    *y = p ? p->cam_y : -0.219f;
}

static void capture_gauge_offset(int id, int dir, float *x, float *y)
{
    const CaptureProfile *p = capture_profile(id);
    /* Boss2's art convention is inverted (dir -1 is localScale +1), so the
     * serialized GagePositon mirrors with -sign(dir), not sign(dir). */
    float mx = (id == 12) ? (dir < 0 ? 1.0f : -1.0f)
                          : (dir < 0 ? -1.0f : 1.0f);
    *x = (p ? p->gage_x : 1.812f) * mx;
    *y = p ? p->gage_y : 0.228f;
}

static void start_world_capture(int ei)
{
    if (G.h_active || G.state != ST_PLAY) return;
    if (G.capture_lock_t > 0.0f) return;
    if (ei < 0 || ei >= G.nenemies) return;
    /* EnemyHitPrecenter starts FuckStart for whichever capturable enemy's
     * body touches the downed player.  There is no "owner" restriction in
     * the PC state machine. */
    Enemy *e = &G.enemies[ei];
    if (e->dead || !enemy_uses_world_capture(e->id)) return;

    float player_x = G.px;
    G.h_world = 1;
    G.h_active = 1;
    G.h_loaded = 0;
    G.h_enemy = ei;
    G.h_enemy_id = e->id;
    /* Boss2Bullet and Boss2HobakuBullet release themselves while the player's
     * stopInputAction is set.  A capture sets that action, so the boss's
     * remaining shots cannot stay in the arena behind the close-up.  Player
     * shots are not self-released by stopInputAction and must remain. */
    if (e->id == 12) {
        int keep = 0;
        for (int i = 0; i < G.nbullets; i++) {
            Bullet *b = &G.bullets[i];
            if (!b->friendly && (b->kind == 4 || b->kind == 5)) continue;
            if (keep != i) G.bullets[keep] = *b;
            keep++;
        }
        G.nbullets = keep;
    }
    int scene = enemy_capture_scene(e->id);
    G.h_id = scene ? scene : e->gameover;
    G.h_t = 0.0f;
    G.h_zoom_t = 0.0f;
    G.h_anim_t = 0.0f;
    G.h_gameover_t = 0.0f;
    /* GamePhase's _fuckingFlame does not tick in State_Pl_Down; it starts
     * counting at FuckStart.  The 1,200 frames are therefore 450 before the
     * break plus 750 after it, regardless of time already spent down before
     * the enemy touched her. */
    G.h_break = 0;
    G.h_phase = 0;
    G.h_hp_drain_t = 0.0f;
    G.h_hp_drain_n = 0;
    G.h_snd_t = 0.0f;
    G.h_snd_i = 0;
    G.h_presses = 0;
    G.h_need = G.down_need > 0 ? G.down_need : escape_press_need(5);
    G.gauge_key_side = 0;
    /* Ground the whole pair on the player's walkway.  A frog can touch the
     * downed player during its jump; the authored pair may start in mid-air
     * but must not stay there.  Computed before e->dir is overwritten so the
     * floor probe uses the captured player's current position. */
    capture_begin_ground(e);
    /* GamePhase never resets LevarGachaView.localPosition when a capture
     * starts; FuckingUpdateAction immediately moves it to GagePositon. */
    G.prev_left = G.prev_right = 0;
    /* Keep the previous state for the shared Fuck bookkeeping; the authored
     * H pair drawing is what is rendered, not a second player pose. */
    G.capture_prev_pose = G.pstate;
    G.capture_prev_t = (G.pstate == PS_DOWN) ? G.down_timer : G.pstate_t;
    G.down = 0;
    G.down_enemy = -1;
    G.down_presses = 0;
    G.down_timer = 0.0f;
    G.getup_t = 0.0f;
    G.down_funbari = 0;
    G.pstate = PS_FUCK;
    G.pstate_t = 0.0f;
    G.pvx = G.pvy = 0.0f;
    G.on_ground = 0;
    /* FuckingUpdateAction pins the player transform to FuckingCameraPostion
     * (the CameraPostion child) when it exists.  That same point is the
     * fuckRenderCamera target, so the close-up is centred on the action. */
    /* The captor has already turned toward the downed player (PC
     * State_*_Stand/Walk flip localScale.x every frame), so resolve the
     * facing before the serialized children are read: CameraPostion and
     * GagePositon mirror with it. */
    /* PC State_*_Stand: player.x > e.x ? +1 : -1 (State_WhiteMon_Stand.cs),
     * so an exact overlap still faces left.  State_Boss2_Hobaku never changes
     * localScale, so Boss 2 keeps the direction its last Move/Jump set. */
    if (e->id != 12)
        e->dir = (player_x > e->x) ? 1 : -1;
    float cam_x, cam_y;
    capture_camera_offset(e->id, e->dir, &cam_x, &cam_y);
    G.px = e->x + cam_x;
    /* FuckingUpdateAction pins PlayerView.root (the feet) to
     * FuckingCameraPostion; G.py stores that root plus PL_HH. */
    G.py = e->y + cam_y + PL_HH;
    /* State_Pl_Fuck does not flip the player; preserve her facing. */
    G.h_captor_x = e->x;
    e->ai_state = 3;         /* capture state, retained for draw/animation */
    e->ai_t = 0.0f;
    e->anim_t = 0.0f;
    /* PC GamePhase calls EnemyOnDownPlayerSeachExit for every enemy while the
     * player is in State_Pl_Fuck.  Only tentacles and slimes react: DrawNear /
     * Move return to Stand.  Without this, other nearby NPCs stayed frozen in
     * their down-chase attack pose inside the close-up. */
    for (int i = 0; i < G.nenemies; i++) {
        if (i == ei) continue;
        Enemy *other = &G.enemies[i];
        if (other->dead || !other->active) continue;
        if (other->id == 1 && other->ai_state == 2) {
            other->ai_state = 0;
            other->ai_t = 0.0f;
            other->anim_t = 0.0f;
        } else if (other->id == 3 && other->ai_state == 1) {
            other->ai_state = 0;
            other->ai_t = 0.0f;
            other->anim_t = 0.0f;
        }
    }
    G.state = ST_H;
    set_toast("");
}

static void start_capture_for_enemy(int ei)
{
    if (ei < 0 || ei >= G.nenemies) return;
    Enemy *e = &G.enemies[ei];
    /* PC EnemyHitPrecenter only enters State_Pl_Fuck when this enemy has a
     * FuckingCameraPostion.  Enemies without one are Funbari contacts below;
     * they must never be redirected to a pre-rendered H/game-over stream. */
    if (e->dead || e->hp <= 0 || !e->active) return;
    if (G.capture_lock_t > 0.0f) return;
    if (!enemy_uses_world_capture(e->id)) return;
    /* EnemyHitPrecenter returns while DamageFlame/MutekiFlame/SaiminFlame is
     * active.  A knockdown sets these, so body contact cannot start the H
     * until the invulnerability window has expired. */
    if (G.invuln > 0 || G.damage_t > 0 || G.saimin_t > 0) return;
    start_world_capture(ei);
}

/* Fake Udonge's grab is an in-world Fuck state, not the h/13 CG.  The
 * authored 13 game-over entry is H0, but State_NUdonge_Fuck raises the PC
 * FuckingEnemyId to 14 for mode 3 and 15 for mode 5 at frame 450. */
/* Last authored pair frame drawn for the captured fake clone.  If the
 * h/fake13 stream is closed or starved while the capture still runs, the draw
 * path must keep the pair (or skip the actor) instead of falling through to
 * the actor-bank art and its 48x60 debug placeholder: on the closed-stream
 * hand-off that placeholder is the mauve square seen in the fade to game
 * over. */
static GLuint fake_h_last_tex;
static float fake_h_last_w = FAKE_H_W;
static float fake_h_last_h = FAKE_H_H;
static int fake_h_have_frame;

static void start_fake_h(int ei, int saimin_ctx)
{
    if (G.h_active || G.state != ST_PLAY) return;
    if (ei < 0 || ei >= G.nenemies) return;
    if (G.capture_lock_t > 0.0f) return;
    /* EnemyHitPrecenter.Apply returns during the damage and invulnerability
     * windows.  State_NUdonge_Dash.OnPlayerToDamage bypasses Apply while
     * SaiminFlame is active, so keep the hypnotized grab and block only the
     * post-rescue re-grab. */
    if (G.saimin_t <= 0 && (G.invuln > 0 || G.damage_t > 0)) return;
    Enemy *e = &G.enemies[ei];
    if (e->dead || e->hp <= 0 || !e->active || e->id != 13) return;

    int mode;
    if (saimin_ctx) {
        /* State_NUdonge_Fuck's constructor: a count other than 2 is reset,
         * and saimin sets it to 1.  The 6/2/4 branch is the first grab; 5/3
         * only after a second clone sets NUdongeFuckCnt to 2 and restarts. */
        if (G.fake_h_count != 2) G.fake_h_count = 1;
        if (G.fake_h_count < 2) {
            float v = (float)rand() / (float)RAND_MAX;
            mode = (v > 0.66f) ? 6 : (v > 0.33f) ? 2 : 4;
        } else {
            mode = (rand() & 1) ? 5 : 3;
        }
    } else {
        G.fake_h_count = 0;
        mode = (rand() & 1) ? 1 : 6;
    }

    if (G.h_loaded) { pack_stream_close(&G.hstage); G.h_loaded = 0; }
    if (G.hfake_loaded) { pack_stream_close(&G.hfake); G.hfake_loaded = 0; }
    fake_h_last_tex = 0;
    fake_h_have_frame = 0;
    char path[256];
    snprintf(path, sizeof(path), "%s/h/fake13.udp", UDONGE_DATA_DIR);
    G.hfake_loaded = pack_stream_open(&G.hfake, path);

    G.fake_h_cam = 1;
    G.h_world = 2;
    G.h_active = 1;
    G.h_enemy = ei;
    G.h_enemy_id = 13;
    G.h_id = 13;                 /* EnemyHitPrecenter's EnemyData[13].GameOverNo */
    G.h_fake_mode = mode;
    G.h_fake_stage = 0;
    G.h_t = 0.0f;
    G.h_zoom_t = 0.0f;
    G.h_anim_t = 0.0f;
    G.h_break = 0;
    G.h_phase = 0;
    G.h_gameover_t = 0.0f;
    G.h_hp_drain_t = 0.0f;
    G.h_hp_drain_n = 0;
    G.h_snd_t = 0.0f;
    G.h_snd_i = 0;
    G.h_presses = 0;
    G.h_need = G.down_need > 0 ? G.down_need : escape_press_need(5);
    G.gauge_key_side = 0;
    G.prev_left = G.prev_right = 0;
    G.capture_prev_pose = G.pstate;
    G.capture_prev_t = (G.pstate == PS_DOWN) ? G.down_timer : G.pstate_t;
    G.down = 0;
    G.down_enemy = -1;
    G.down_presses = 0;
    G.down_timer = 0.0f;
    G.getup_t = 0.0f;
    G.down_funbari = 0;
    G.pstate = PS_FUCK;
    G.pstate_t = 0.0f;
    G.pvx = G.pvy = 0.0f;
    G.on_ground = 0;
    /* Every capture scene, including the fake clone's in-world H, settles on
     * the player's walkway instead of playing in mid-air. */
    capture_begin_ground(e);
    /* FuckingCameraPostion is not present in the extracted prefab.  The H
     * drawings are the pair canvas centred on the captor (242x152 @ 100 PPU),
     * so pin the hidden player at the captor root; the art itself carries both
     * characters. */
    G.px = e->x;
    G.py = e->y + PL_HH;
    G.h_captor_x = e->x;
    e->dir = (G.px < e->x) ? -1 : 1;
    e->ai_state = 3;          /* Fuck state, retained for draw/anim */
    e->ai_t = 0.0f;
    e->anim_t = 0.0f;
    e->vx = e->vy = 0.0f;
    G.state = ST_H;
    set_toast("");
}

static void start_h(int id)
{
    if (G.h_active || G.state != ST_PLAY) return;
    G.fake_h_cam = 0;
    if (id <= 0) return;   /* never fall back to a shared generic H scene */
    if (id == 13) {
        /* All fake-Udonge grab paths (body contact while saimin, a downed
         * body contact, or the end of the saimin timer) are the authored
         * in-world H.  Find the clone that owns the grab. */
        int best = -1;
        float best_d = 1e9f;
        for (int i = 0; i < G.nenemies; i++) {
            Enemy *e = &G.enemies[i];
            if (e->dead || !e->active || e->id != 13) continue;
            float d = fabsf(e->x - G.px) + fabsf(e->y - G.py) * 0.5f;
            if (d < best_d) { best_d = d; best = i; }
        }
        if (best >= 0) { start_fake_h(best, G.saimin_t > 0); return; }
        return;
    }
    /* Whitelist: the red slime's State_Pl_RedSlime_* is the only capture this
     * entry takes.  h/<id>.udp is each monster's *GameOver* CG - the spider's
     * first frame carries the baked GAME OVER banner - so every other captor
     * must use its authored in-world capture (State_Spider_Fuck.PlayAnime
     * ("sex1"), State_WhiteMon_Fuck, State_Boss2_Hobaku ...).  A whitelist
     * also rejects ids that have no capture profile at all (enemy_capture_scene
     * maps 4 -> 4 and 14 -> 16), so a future caller cannot reopen loss art. */
    if (id != 8) return;
    /* State_Pl_RedSlime_* is drawn in the stage, not as a full-screen CG:
     * the player's renderer swaps to the red_H drawings while the camera and
     * stage keep running.  h_world 3 marks that in-world engulf (1 and 2 are
     * the authored world captures) so the stage stays resident, no black
     * transition frame is painted and the capture-camera path is not used. */
    G.h_world = 3;
    G.h_enemy = -1;
    G.h_enemy_id = 0;
    if (G.h_loaded) { pack_stream_close(&G.hstage); G.h_loaded = 0; }
    /* FuckEndAction throws the player away from the captor's scale.  Remember
     * which side the grabber stood on; the streamed state has no Enemy ptr. */
    G.h_captor_x = G.px;
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->dead) continue;
        if (e->id != id && e->gameover != id) continue;
        if (fabsf(e->x - G.px) > 8.0f) continue;
        G.h_captor_x = e->x;
        break;
    }
    /* The in-world engulf keeps the stage, the NPC banks and the actors on
     * screen and uploads only the sheets of the current red_H phase in
     * draw_red_h_world(); nothing here touches the texture pool. */
    G.h_loaded = 0;
    G.h_last_tex = 0;
    G.h_last_w = G.h_last_h = 0;
    G.h_active = 1;
    G.h_id = id;
    G.h_t = 0;
    G.h_break = 0;
    G.h_gameover_t = 0;
    G.h_snd_t = 0;
    G.h_snd_i = 0;
    G.h_phase = 0;
    G.red_count = 1;
    G.red_dmg_n = 0;
    G.h_presses = 0;
    G.h_need = G.down_need > 0 ? G.down_need : escape_press_need(5);
    G.gauge_key_side = 0;
    /* PC State_Pl_RedSlime_Face starts with the current Data.Hp.  A 0 HP
     * (downed) hit must not be raised to 100; the H5 drain then ends in the
     * authored game over. */
    G.h_hp = G.hp;
    G.down = 0;
    G.down_enemy = -1;
    G.pvx = G.pvy = 0;
    G.state = ST_H;
    /* PC keeps the current stage/boss BGM running under the H scene. */
    set_toast("");
}

static char g_red_h_world_clip[24];

/* The engulf re-uploads the player's red_H sheets (start_h); they must not
 * stay resident while a stage owns the texture pool again.  Idempotent. */
static void release_red_h_player_art(void)
{
    if (!g_player_anim_loaded) return;
    pack_release_clip_textures(&g_player_anim, "pl/H_", "pl/red_H");
    /* The hypnosis Stand animation shares the released H_ prefix but is still
     * needed in normal play.  Keep its eight frames resident. */
    pack_reload_clip_textures(&g_player_anim, "pl/H_saimin", NULL);
    /* draw_red_h_world's cache names sheets that no longer exist. */
    g_red_h_world_clip[0] = '\0';
}

static float enemy_knockback_speed(int enemy_index)
{
    if (enemy_index >= 0 && enemy_index < G.nenemies) {
        const EnemyStat *st = stat_for(G.enemies[enemy_index].id);
        if (st && st->knockback > 0.0f)
            return st->knockback * 2.0f * 0.02f;   /* AddForce, 50 Hz step */
    }
    return 4.0f;   /* Stage 1 PlKnockBack 100 -> 200 * 0.02 */
}

static void player_damage(int dmg, float from_x, int gameover_id,
                          int enemy_index, int body_contact)
{
    if (G.h_active) return;
    int eid = (enemy_index >= 0 && enemy_index < G.nenemies)
                  ? G.enemies[enemy_index].id : 0;
    /* State_NUdonge_Dash.OnPlayerToDamage starts its in-world H even while
     * SaiminFlame is active: Apply() returns, but OnPlayerDmage still runs.
     * Only the Dash state owns that hook; a clone in Wait/Jump/Land that
     * happens to touch the hypnotized player must not capture. */
    if (body_contact && eid == 13 && G.saimin_t > 0 &&
        enemy_index >= 0 && enemy_index < G.nenemies &&
        G.enemies[enemy_index].ai_state == 1) {
        start_fake_h(enemy_index, 1);
        return;
    }
    if (G.down) {
        /* EnemyHitPrecenter.Apply returns while DamageFlame, MutekiFlame or
         * SaiminFlame is active. */
        if (G.invuln > 0 || G.damage_t > 0 || G.saimin_t > 0) return;
        /* EnemyHitPrecenter.Apply while State_Pl_Down is active:
         *   EnemyCollect == null                -> FunbariFlame = 300
         *   View.FuckingCameraPostion != null   -> FuckStart
         *   otherwise                           -> FunbariFlame = 300
         * Projectile hits pass EnemyCollect == null, so a WhiteMon or Boss 2
         * shot cannot capture an already-downed player even though its owner
         * has a capture scene.  Body contact from a world captor starts its
         * authored FuckStart; a body contact with no capture scene (including
         * RedSlime, whose H starts from its projectile, not its body) sets
         * FunbariFlame instead. */
        if (body_contact && G.invuln <= 0 && G.damage_t <= 0 &&
            enemy_index >= 0 && enemy_index < G.nenemies &&
            enemy_uses_world_capture(eid)) {
            start_capture_for_enemy(enemy_index);
            return;
        }
        /* No authored capture: the PC starts the 300-frame Funbari window and
         * leaves the down state.  It does not open Game Over on this hit. */
        G.down_funbari = 300;
        G.down_presses = 0;
        G.gauge_key_side = 0;
        return;
    }
    if (G.invuln > 0 || G.damage_t > 0 || G.saimin_t > 0) return;
    G.hp -= dmg;
    G.invuln = 90;
    G.damage_t = 30;
    G.shake = 0.25f;
    float kb = enemy_knockback_speed(enemy_index);
    if (G.hp <= 0) {
        if (G.stage_index == 5) {
            /* Stage3Boss.LateUpdate sets FunbariDeathFlg and FuckingEnemyId=16.
             * GamePhase then starts State_Pl_Down and GameOverSceneCng: a 1 s
             * fade, a 1 s hold, then the GameOver scene.  Do not open the CG
             * on the hit frame. */
            G.hp = 0;
            G.down = 1;
            G.down_enemy = enemy_index;
            G.down_presses = 0;
            G.down_timer = 0.0f;
            G.gauge_key_side = 0;
            G.down_funbari = 0;
            G.down_anim = rand() & 1;
            G.pstate = PS_DOWN;
            G.pstate_t = 0;
            G.pvx = G.pvy = 0;
            G.on_ground = 1;
            begin_gameover_fade(16);
            return;
        }
        int go = gameover_id;
        if (go < 0) {
            go = (enemy_index >= 0 && enemy_index < G.nenemies)
                     ? G.enemies[enemy_index].gameover : 0;
        }
        if (go < 0 || go > 16) go = 0;
        if (G.down_funbari > 0) {
            /* EnemyHitPrecenter has already started State_Pl_Down, then sets
             * FunbariDeathFlg because the stale FunbariFlame is still > 0.
             * GamePhase's next update clears the timer and opens Game Over with
             * this attacker's GameOverNo.  Healing first raises HP and avoids
             * this branch entirely. */
            G.hp = 0;
            G.down = 1;
            G.down_enemy = enemy_index;
            G.down_presses = 0;
            G.down_timer = 0.0f;
            G.gauge_key_side = 0;
            G.down_funbari = 0;
            G.pstate = PS_DOWN;
            G.pstate_t = 0;
            G.pvx = G.pvy = 0;
            G.on_ground = 1;
            begin_gameover_fade(go);
            return;
        }
        /* EnemyHitPrecenter starts State_Pl_Down for every enemy that brings
         * HP to zero.  The floor tentacle bed has no FuckingCameraPostion and
         * therefore follows the ordinary down/escape/get-up path. */
        G.hp = 0;
        G.down = 1;
        G.down_enemy = enemy_index;
        G.down_presses = 0;
        G.down_timer = 0.0f;
        G.down_anim = rand() & 1;
        G.gauge_key_side = 0;
        G.down_funbari = 0;
        G.pstate = PS_DOWN;
        G.pstate_t = 0;
        /* EnemyHitPrecenter applies the authored knockback before entering
         * State_Pl_Down; the down body is not frozen in mid-air. */
        G.pvx = (from_x < G.px) ? kb : -kb;
        G.pvy = kb;
        G.on_ground = 0;
        set_toast("");
        audio_play_se("Dmg");
    } else {
        G.pvx = (from_x < G.px) ? kb : -kb;
        G.pvy = kb;
        /* EnemyHitPrecenter zeroes velocity, then AddForce gives the body a
         * +knockback launch.  Leave the ground so Box2D friction does not act
         * during the airborne part of the slide. */
        G.on_ground = 0;
        G.damage_anim = rand() & 1; /* CngAnime(Hirumi_1/Hirumi_2) */
        G.pstate = PS_DAMAGE;
        G.pstate_t = 0;
        /* State_Pl_Damage replaces the Run animation, so its PlaySe events
         * stop.  Reset the port's step clock when the slide hit starts; the
         * next Kutyu must wait for the new Run clip's first event. */
        G.foot_t = 0.0f;
        /* EnemyHitPrecenter plays Audio/SE/Dmg for every damaging hit; the
         * old port only played it when the hit also caused Down. */
        audio_play_se("Dmg");
    }
}

/* The PC Enemy Body_Hit colliders, converted from their authored prefab
 * position into the sprite-centre space used by Enemy.x/y.  Each entry is
 * (width, height, centre-x, centre-y) in world units.  The old w*0.38/h*0.42
 * approximation made every creature a differently-sized box: for example the
 * frog is 1.102x0.740 at +0.023,-0.413, not 0.78x0.87 at its sprite centre. */
static const float g_enemy_body[64][4] = {
    [1]  = { 0.917f, 0.841f,  0.243f, -0.609f },
    [2]  = { 1.102f, 0.740f,  0.023f, -0.413f },
    [3]  = { 1.152f, 0.813f,  0.055f, -0.897f },
    /* Boss1View.bodyCollider: CapsuleCollider2D size 1.27x0.66, offset 0.
     * Vertical capsules with height below their width resolve to a 1.27-unit
     * circle, so the AABB the port needs is 1.27x1.27 around the sprite. */
    [4]  = { 1.270f, 1.270f,  0.0f,   0.0f },
    [5]  = { 0.876f, 0.694f,  0.036f, -0.208f },
    /* Enemy6 Body_Hit PolygonCollider2D: authored points with the prefab's
     * (-0.03,+0.34) offset, converted from the 0.42 sprite pivot. */
    [6]  = { 0.262f, 0.176f,  0.018f, -0.127f },
    [7]  = { 0.050f, 3.469f,  0.015f,  0.050f },
    /* Enemy8's Body_Hit is a PolygonCollider2D.  Include its authored
     * m_Offset (-0.03,+0.34): the raw point bounds alone put the box 0.34
     * units too low after the packed sprite-centre conversion. */
    [8]  = { 0.776f, 0.677f,  0.008f, -0.196f },
    /* RedSlime/Spider Body_Hit polygons carry the same authored
     * PolygonCollider2D m_Offset (-0.03,+0.34) as Enemy8.  The raw point
     * bounds alone left both bodies 0.34 units too low, under the shots and
     * melee arcs: standing shots passed over the slime and just under every
     * little spider. */
    [9]  = { 1.079f, 0.777f,  0.052f, -0.576f },
    /* WhiteMon Body_Hit points are 1.152x0.813.  Its 0.245112 pivot puts the
     * sprite centre 1.084 above the root at h=4.25, so the authored
     * (-0.03,+0.34) offset is already included in this centre-y.  The box
     * bottom (-1.077) is the foot point; do not subtract the offset again. */
    [10] = { 1.152f, 0.813f,  0.049f, -0.671f },
    [11] = { 0.962f, 0.591f,  0.021f, -0.317f },
    /* ◆BossView◆ (Boss2) PolygonCollider2D bounds relative to its
     * 3.76 m sprite centre (pivot y=0.12). */
    [12] = { 1.725f, 1.639f,  0.190f, -0.611f },
    /* 偽うどんげ prefab PolygonCollider2D bounds, converted from its 1.52 m
     * sprite pivot to the sprite-centre space used by Enemy.x/y. */
    [13] = { 0.324f, 1.015f, -0.008f, -0.200f },
    /* Boss3View.bodyHitCollider is the child Body_Hit CircleCollider2D:
     * radius 0.53 at (-0.46,-0.10), not the root bodyCol2D radius 0.47. */
    [14] = { 1.060f, 1.060f, -0.460f, -0.100f },
    [15] = { 2.768f, 2.250f,  0.109f,  0.000f },
    /* Boss1Arm PolygonCollider2D bounds with its authored (-0.03, 0.34)
     * offset; its Enemy.y is the sprite centre, 0.8064 above the arm
     * transform. */
    [41] = { 0.234f, 1.274f,  0.011f, -0.163f },
};

/* Boss1View.OnEnable starts HitBlinkCol: every 0.05 s it disables
 * bodyCollider for one rendered frame, then re-enables it.  A disabled body
 * cannot receive player hitboxes or deal contact damage on that frame. */
static int enemy_body_enabled(const Enemy *e)
{
    if (e->id != 4) return 1;
    return fmodf(e->anim_t, 0.05f) >= (1.0f / 60.0f);
}

/* Both boss deaths call BodyHitCollider.SetActive(false) in BossEndEffect.
 * The boss slot stays active (it still draws the corpse pose) so the HP-zero
 * branch is not re-entered and the death clock does not restart. */
static int enemy_targetable(const Enemy *e)
{
    return !(e->boss && G.boss_state == 3);
}

static int enemy_hitbox(Enemy *e, float *cx, float *cy, float *hw, float *hh)
{
    *cx = e->x;
    *cy = e->y;
    if (e->id > 0 && e->id < 64 && g_enemy_body[e->id][0] > 0.0f) {
        *hw = g_enemy_body[e->id][0] * 0.5f;
        *hh = g_enemy_body[e->id][1] * 0.5f;
        *cx += g_enemy_body[e->id][2];
        *cy += g_enemy_body[e->id][3];
        return 1;
    }
    *hw = e->w * 0.38f;
    *hh = e->h * 0.42f;
    if (e->id == 7) {
        /* The body is a tall pillar; its origin is the bottom pivot, so the
         * default centre-at-origin box only covers the base. */
        *hh = 2.10f;
    }
    return 1;
}

/* Exact authored PolygonCollider2D body shapes from the serialized prefabs
 * (Body_Hit components), converted to the sprite-centre space used by
 * Enemy.x/y.  The small AABBs in g_enemy_body remain the quick-reject and
 * fallback bounds; these polygons remove the empty corners. */
static const float g_poly_worm[5][2] = {
    { -0.0367f, -0.0275f }, { -0.1424f, -0.0958f },
    { 0.0130f, -0.2268f }, { 0.1784f, -0.0952f },
    { 0.0765f, -0.0272f },
};
static const float g_poly_arm[4][2] = {
    { -0.0048f, 0.4860f }, { -0.1282f, -0.6505f },
    { 0.0099f, -0.8120f }, { 0.1502f, -0.6560f },
};
static const float g_poly_nise[5][2] = {
    { -0.1940f, 0.3118f }, { -0.2032f, -0.5787f },
    { 0.0209f, -0.7172f }, { 0.1850f, -0.5822f },
    { 0.1872f, 0.3172f },
};
static const float g_poly_boss2[8][2] = {
    { 0.1678f, 0.2086f }, { -0.5671f, -0.4379f },
    { -0.6724f, -0.9299f }, { 0.2453f, -1.4305f },
    { 0.7753f, -0.9209f }, { 1.0524f, -0.6422f },
    { 0.9248f, -0.1020f }, { 0.5758f, 0.1723f },
};
/* EmRedSlime and 雑魚スパイダー Body_Hit polygons.  Converted from the
 * prefab root to the sprite-centre space used by Enemy.x/y, including the
 * collider's authored (-0.03,+0.34) offset. */
static const float g_poly_slime[5][2] = {
    { -0.2344f, -0.1869f }, { -0.5177f, -0.5729f },
    {  0.0139f, -0.9637f }, {  0.5615f, -0.5898f },
    {  0.3100f, -0.1884f },
};
static const float g_poly_spider[5][2] = {
    { -0.1799f, -0.0277f }, { -0.4895f, -0.4219f },
    {  0.0139f, -0.6117f }, {  0.4723f, -0.4243f },
    {  0.2322f, -0.0210f },
};

typedef struct { const float (*p)[2]; int n; } EnemyPoly;
static EnemyPoly enemy_body_polygon(int id)
{
    EnemyPoly p = { NULL, 0 };
    if (id == 6) { p.p = g_poly_worm; p.n = 5; }
    else if (id == 9) { p.p = g_poly_slime; p.n = 5; }
    else if (id == 11) { p.p = g_poly_spider; p.n = 5; }
    else if (id == 12) { p.p = g_poly_boss2; p.n = 8; }
    else if (id == 13) { p.p = g_poly_nise; p.n = 5; }
    else if (id == 41) { p.p = g_poly_arm; p.n = 4; }
    return p;
}

static int point_in_poly(float px, float py, const float (*p)[2], int n)
{
    int inside = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = p[i][0], yi = p[i][1];
        float xj = p[j][0], yj = p[j][1];
        if ((yi > py) != (yj > py) &&
            px < (xj - xi) * (py - yi) / (yj - yi) + xi)
            inside = !inside;
    }
    return inside;
}

static int seg_cross(float ax, float ay, float bx, float by,
                     float cx, float cy, float dx, float dy)
{
    float rx = bx - ax, ry = by - ay, sx = dx - cx, sy = dy - cy;
    float den = rx * sy - ry * sx;
    if (fabsf(den) < 1e-7f) return 0;
    float t = ((cx - ax) * sy - (cy - ay) * sx) / den;
    float u = ((cx - ax) * ry - (cy - ay) * rx) / den;
    return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f;
}

static int poly_overlaps_box(float ex, float ey, EnemyPoly s,
                             float bx, float by, float bhw, float bhh)
{
    float x0 = bx - bhw, x1 = bx + bhw, y0 = by - bhh, y1 = by + bhh;
    if (point_in_poly(bx - ex, by - ey, s.p, s.n)) return 1;
    for (int i = 0; i < s.n; i++) {
        float ax = ex + s.p[i][0], ay = ey + s.p[i][1];
        if (ax >= x0 && ax <= x1 && ay >= y0 && ay <= y1) return 1;
        int j = (i + 1) % s.n;
        float cx = ex + s.p[j][0], cy = ey + s.p[j][1];
        if (seg_cross(ax, ay, cx, cy, x0, y0, x1, y0) ||
            seg_cross(ax, ay, cx, cy, x1, y0, x1, y1) ||
            seg_cross(ax, ay, cx, cy, x1, y1, x0, y1) ||
            seg_cross(ax, ay, cx, cy, x0, y1, x0, y0))
            return 1;
    }
    return 0;
}

static int poly_overlaps_circle(float ex, float ey, EnemyPoly s,
                                float cx, float cy, float r)
{
    if (point_in_poly(cx - ex, cy - ey, s.p, s.n)) return 1;
    for (int i = 0; i < s.n; i++) {
        int j = (i + 1) % s.n;
        float ax = ex + s.p[i][0], ay = ey + s.p[i][1];
        float bx = ex + s.p[j][0], by = ey + s.p[j][1];
        float vx = bx - ax, vy = by - ay;
        float len2 = vx * vx + vy * vy;
        float t = len2 > 0.0f ? ((cx - ax) * vx + (cy - ay) * vy) / len2 : 0.0f;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        float qx = ax + vx * t - cx, qy = ay + vy * t - cy;
        if (qx * qx + qy * qy <= r * r) return 1;
    }
    return 0;
}

/* Authored body shapes that are not boxes: Boss1's vertical capsule
 * resolves to a 0.635-radius circle and Boss3's Body_Hit is a 0.53-radius
 * circle at (-0.46,-0.10).  Testing their AABB corners let shots hit air. */
static int enemy_body_hits_box(Enemy *e, float bx, float by,
                               float bhw, float bhh)
{
    if (e->id == 4)
        return overlaps_circle(e->x, e->y, 0.635f, bx, by, bhw, bhh);
    if (e->id == 14)
        return overlaps_circle(e->x - 0.46f, e->y - 0.10f, 0.53f,
                               bx, by, bhw, bhh);
    EnemyPoly s = enemy_body_polygon(e->id);
    if (s.n > 0)
        return poly_overlaps_box(e->x, e->y, s, bx, by, bhw, bhh);
    float cx, cy, hw, hh;
    enemy_hitbox(e, &cx, &cy, &hw, &hh);
    return overlaps(bx, by, bhw, bhh, cx, cy, hw, hh);
}

static int enemy_body_hits_circle(Enemy *e, float cx, float cy, float r)
{
    if (e->id == 4 || e->id == 14) {
        float ex = e->id == 4 ? e->x : e->x - 0.46f;
        float ey = e->id == 4 ? e->y : e->y - 0.10f;
        float rr = e->id == 4 ? 0.635f : 0.53f;
        float dx = cx - ex, dy = cy - ey;
        return dx * dx + dy * dy <= (r + rr) * (r + rr);
    }
    EnemyPoly s = enemy_body_polygon(e->id);
    if (s.n > 0)
        return poly_overlaps_circle(e->x, e->y, s, cx, cy, r);
    float ecx, ecy, ehw, ehh;
    enemy_hitbox(e, &ecx, &ecy, &ehw, &ehh);
    return overlaps_circle(cx, cy, r, ecx, ecy, ehw, ehh);
}

/* PC PlayerView bodyHitView is a PolygonCollider2D with bounds
 * x=-0.13..0.13, y=0..1.08 from the player root (the feet).  G.py stores the
 * feet + PL_HH, so the standing body is centred 0.54 above the feet.  A
 * downed player scales that collider to 30% in Y around the feet. */
static void player_body_box(float *cx, float *cy, float *hw, float *hh)
{
    float feet = G.py - PL_HH;
    *cx = G.px;
    *hw = 0.13f;
    if (G.down) {
        *cy = feet + 0.162f;
        *hh = 0.162f;
    } else if (G.crouch) {
        /* State_Pl_Crouch scales bodyHitView.localScale.y to 0.5. */
        *cy = feet + 0.270f;
        *hh = 0.270f;
    } else {
        *cy = feet + 0.540f;
        *hh = 0.540f;
    }
}

/* SeiekiField.OnTriggerEnter2D/OnTriggerExit2D set ZamenDmgFlg only while the
 * player's body overlaps the authored field polygon.  The field is a thin
 * sloped strip, so a corner-only test can miss it; use the same polygon/box
 * overlap test as the enemy body colliders. */
static int stage2_field_overlap(void)
{
    if (G.stage_index != 1) return 0;
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    EnemyPoly field = { STAGE2_FIELD_POLY, STAGE2_FIELD_POINTS };
    /* The PC polygon top is -12.941.  The port's foreground surface at
     * x47.0 stands the player at -12.904, a 0.037 gap, so the exact polygon
     * never reaches the visible pool surface.  Lower the test box by 0.04
     * so the surface line is inside the field; the x40 shelf is 0.20 above
     * the field and stays safe.  This is a port surface tolerance, not an
     * extracted PC value. */
    const float surface_margin = 0.04f;
    return poly_overlaps_box(0.0f, 0.0f, field, pcx,
                             pcy - surface_margin * 0.5f,
                             phw, phh + surface_margin * 0.5f);
}

/* PlayerStateBase.ExUpdate: _zamenFlame is a field on the current player
 * state object, so every state transition starts a fresh 60-frame count.  It
 * decrements while the field flag is set, removes 1 HP at zero, then resets to
 * 30.  HP never goes below 1.  The timer is not reset on field exit; only a
 * state change resets it. */
static void update_zamen_field(void)
{
    if (G.pstate != G.zamen_pstate) {
        G.zamen_pstate = G.pstate;
        G.zamen_flame = 60;
    }
    if (G.stage_index != 1) return;
    if (!stage2_field_overlap()) return;
    if (G.zamen_flame > 0) G.zamen_flame--;
    if (G.zamen_flame <= 0) {
        if (G.hp > 1) G.hp--;
        G.zamen_flame = 30;
    }
    /* PC SeiekiField only sets ZamenDmgFlg.  It never enters State_Pl_Damage
     * and never starts the hit blink, so do not set G.invuln or G.damage_t
     * here.  The white HUD overlay is the only field feedback. */
}

static float player_floor_top(float x0, float x1, float feet,
                              float max_lift, float max_drop);

#if UDONGE_PREVIEW == 98
/* Temporary probe: drop onto the egg pool surface, log the real support
 * height and field overlap, then start the Suberi slide on the bank. */
static void preview_p98_probe(void)
{
    static int phase = 0, last = -1;
    if (phase == 0 && G.time > 2.0f) {
        phase = 1;
        G.px = 46.8f; G.py = -11.8f;
        G.pvx = G.pvy = 0.0f; G.on_ground = 0;
        G.camx = 47.0f; G.camy = -12.2f;
        G.hp = 100; G.zamen_flame = 60;
        G.invuln = 0;
        G.nenemies = 0;   /* isolate the field/slide probe */
        npc_diag("p98 drop x46.8");
        for (int i = 44; i <= 50; i++) {
            float f = player_floor_top((float)i - PL_HW, (float)i + PL_HW,
                                       -12.2f, 0.60f, 1.0f);
            npc_diag("p98 floor x=%d y=%.3f", i, (double)f);
        }
    }
    if (phase == 1 && G.time > 7.0f) {
        phase = 2;
        G.px = 47.6f; G.py = -12.2f;
        G.pvx = G.pvy = 0.0f; G.on_ground = 0;
        G.suberu_t = 420; G.invuln = 999; G.hp = 100;
        G.camx = 47.3f; G.camy = -12.5f;
        npc_diag("p98 slide x47.6");
    }
    int frame = (int)(G.time * 60.0f);
    if (frame != last && frame % 10 == 0) {
        last = frame;
        float feet = G.py - PL_HH;
        float floor = player_floor_top(G.px - PL_HW, G.px + PL_HW,
                                       feet, 0.04f, 0.60f);
        npc_diag("p98 t=%.2f ph=%d px=%.3f py=%.3f feet=%.3f floor=%.3f "
                 "ov=%d hp=%d zf=%d ps=%d gnd=%d pvx=%.2f sub=%d inv=%d dmg=%d",
                 (double)G.time, phase, (double)G.px, (double)G.py,
                 (double)feet, (double)floor, stage2_field_overlap(),
                 G.hp, G.zamen_flame, G.pstate, G.on_ground,
                 (double)G.pvx, G.suberu_t, G.invuln, G.damage_t);
    }
}
#endif

#if UDONGE_PREVIEW == 92
/* Temporary field probe: stand on the x40 egg shelf, then in the exposed
 * x46.8/x47.0 pit, and log the body/field overlap and HP. */
static void preview_zamen_probe(void)
{
    static int phase = 0;
    static int last_log = -1;
    if (phase == 0 && G.time > 3.0f) {
        phase = 1;
        G.px = 46.8f; G.py = -12.5f;
        G.pvx = G.pvy = 0.0f;
        G.camx = 46.8f; G.camy = -12.0f;
        npc_diag("p92 move x46.8");
    } else if (phase == 1 && G.time > 6.0f) {
        phase = 2;
        G.px = 47.0f; G.py = -12.5f;
        G.pvx = G.pvy = 0.0f;
        G.camx = 47.0f; G.camy = -12.0f;
        npc_diag("p92 move x47.0");
    }
    int frame = (int)(G.time * 60.0f);
    if (frame != last_log && frame % 15 == 0) {
        last_log = frame;
        float feet = G.py - PL_HH;
        float floor = player_floor_top(G.px - 0.13f, G.px + 0.13f,
                                       feet, 0.04f, 0.55f);
        npc_diag("p92 t=%.2f px=%.3f py=%.3f feet=%.3f floor=%.3f "
                 "overlap=%d hp=%d zf=%d pstate=%d ground=%d",
                 (double)G.time, (double)G.px, (double)G.py,
                 (double)feet, (double)floor, stage2_field_overlap(),
                 G.hp, G.zamen_flame, G.pstate, G.on_ground);
    }
}
#endif

/* PC EnemyView.downPlayerSeachHit is a 9.6x5.4 trigger on every capturable
 * enemy; its authored centre is slightly different per prefab.  This is the
 * trigger that enters State_Enemy1_DrawNear / State_Enemy3_Move when the
 * player is lying on the floor. */
static int enemy_down_search_hit(const Enemy *e)
{
    float ox = 0.0f, oy = 0.0f;
    switch (e->id) {
    case 1:  ox =  0.322f; oy = -0.414f; break;
    case 2:  ox =  0.102f; oy = -0.167f; break;
    case 3:  ox =  0.000f; oy = -0.372f; break;
    case 5:  ox =  0.000f; oy =  0.378f; break;
    case 6:  ox =  0.000f; oy =  0.377f; break;
    case 8:  ox =  0.000f; oy =  0.058f; break;
    case 11: ox =  0.000f; oy = -0.020f; break;
    default: ox =  0.000f; oy =  0.000f; break;
    }
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    return fabsf(pcx - (e->x + ox)) < 4.80f + phw &&
           fabsf(pcy - (e->y + oy)) < 2.70f + phh;
}

/* EmSpiderView.playerSearchFall: the authored CircleCollider2D is diameter
 * 6.86 (radius 3.43), centred 0.18 below the prefab root.  This is the trigger
 * that drops a hanging spider (State_Spider_fall), not PlayerSeach_Hit.  The
 * old drop check reused the 6.78x3.93 search box, so a player standing under
 * a spider could be outside it.  Source: build/dump_spider_fall.py reading
 * level5's 雑魚スパイダー instances. */
static int spider_player_fall_hit(const Enemy *e)
{
    float cx = e->x;
    float cy = e->y - e->h * 0.388883f - 0.18f;
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    /* Circle vs the player's body box: the closest point on the box. */
    float dx = fabsf(pcx - cx);
    float dy = fabsf(pcy - cy);
    float qx = dx > phw ? dx - phw : 0.0f;
    float qy = dy > phh ? dy - phh : 0.0f;
    return qx * qx + qy * qy <= 3.43f * 3.43f;
}

/* PC Enemy1/2/3 PlayerSeach_Hit boxes.  They are authored 3.81x1.23,
 * 5.54x3.10 and 5.64x2.28 triggers; the previous fixed search_x = 8.5/6.0
 * made every species start acting far outside its actual PC search area.
 *
 * The user found the PC monsters a little more eager than this port.  Add a
 * small contact margin so a player walking into a monster's space is noticed
 * on the same visual beat as on PC, without turning the zones into screen-
 * wide aggro.  This only changes when the authored state machine starts; all
 * attack timings and hitboxes below remain the decompiled values. */
#define ENEMY_AGGRO_PAD_X 0.45f
#define ENEMY_AGGRO_PAD_Y 0.12f

static int enemy_player_search_hit(const Enemy *e)
{
    float hw, hh, cy;
    switch (e->id) {
    /* Offsets are the authored PlayerSeach_Hit centres converted to the
     * sprite-centre space used by Enemy.x/y (the same conversion as the
     * body and down-search boxes). */
    case 1: hw = 1.905f + ENEMY_AGGRO_PAD_X;
            hh = 0.6171f + ENEMY_AGGRO_PAD_Y;
            cy = e->y - 0.4140f;
            return ({
                float pcx, pcy, phw, phh;
                player_body_box(&pcx, &pcy, &phw, &phh);
                fabsf(pcx - (e->x + 0.3220f)) < hw + phw &&
                fabsf(pcy - cy) < hh + phh;
            });
    case 2: hw = 2.770f + ENEMY_AGGRO_PAD_X;
            hh = 1.5500f + ENEMY_AGGRO_PAD_Y;
            cy = e->y - 0.1670f;
            return ({
                float pcx, pcy, phw, phh;
                player_body_box(&pcx, &pcy, &phw, &phh);
                fabsf(pcx - (e->x + 0.1020f)) < hw + phw &&
                fabsf(pcy - cy) < hh + phh;
            });
    case 3: hw = 2.820f + ENEMY_AGGRO_PAD_X;
            hh = 1.1407f + ENEMY_AGGRO_PAD_Y;
            cy = e->y + 0.1520f; break;
    /* Stage 2's prefab boxes (half extents; centres converted from the prefab
     * root with enemy_foot_offset()):
     *   red slime Player検知   5.64x2.28 at +1.122
     *   white     PlayerSeach_Hit 7.02x2.28 at +1.122
     *   spider    PlayerSeach_Hit 6.78x3.93 at (0.074, +0.295) */
    case 9: hw = 2.820f + ENEMY_AGGRO_PAD_X;
            hh = 1.1407f + ENEMY_AGGRO_PAD_Y;
            cy = e->y - e->h * 0.42f + 1.122f; break;
    case 10: hw = 3.510f + ENEMY_AGGRO_PAD_X;
             hh = 1.1407f + ENEMY_AGGRO_PAD_Y;
             cy = e->y - e->h * 0.254888f + 1.122f; break;
    case 11: hw = 3.390f + ENEMY_AGGRO_PAD_X;
             hh = 1.967f + ENEMY_AGGRO_PAD_Y;
             cy = e->y - e->h * 0.388883f + 0.2953f; break;
    /* Boss 2's PlayerSeach_Hit is 3.441x4.266 at (-1.1239,+0.9848) from the
     * prefab root; it mirrors with the boss's localScale.x like the sprite. */
    case 12: return ({
                float pcx, pcy, phw, phh;
                player_body_box(&pcx, &pcy, &phw, &phh);
                fabsf(pcx - (e->x + (float)e->dir * 1.1239f)) <
                    1.7205f + phw &&
                fabsf(pcy - (e->y - e->h * 0.38f + 0.9848f)) <
                    2.13305f + phh;
            });
    default: return fabsf(G.px - e->x) < 8.5f;
    }
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    return fabsf(pcx - e->x) < hw + phw &&
           fabsf(pcy - cy) < hh + phh;
}

/* attackPlayerCol2D on EmRedSlime: 3.03 x 4.37 at (0, +1.071) from the
 * prefab root.  The old body-AABB + 0.30 test fired at ~0.97 units instead of
 * the authored 1.52. */
static int red_slime_attack_hit(const Enemy *e)
{
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    float cy = e->y - e->h * 0.42f + 1.071f;
    return fabsf(pcx - e->x) < 1.515f + phw &&
           fabsf(pcy - cy) < 2.185f + phh;
}

/* Enemy7's prefabs carry a non-trigger child named
 * プレイヤーだけを通さない壁 ("wall only the player cannot pass").  It is
 * intentionally not part of the stage collision grid: it blocks Udonge but
 * lets bullets and monsters through. */
static int enemy7_player_wall_solid(float x0, float y0, float x1, float y1)
{
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->id != 7 || e->dead || !e->active) continue;
        /* The child is only the pillar's anti-player wall.  Once every core is
         * gone the PC view is already in State_Enemy7_Break, so Udonge must be
         * able to walk through the gap immediately instead of waiting for the
         * fifty-frame effect sequence or getting trapped by a stale core. */
        int live_cores = 0;
        for (int k = 0; k < e->core_count; k++)
            if (e->core_alive[k]) live_cores++;
        if (live_cores == 0 || e->ai_state == 5) continue;
        float cx = e->x + 0.0776f;
        float cy = e->y - 0.0560f;
        float hw = 0.7179f * 0.5f;
        float hh = 3.8488f * 0.5f;
        if (x1 > cx - hw && x0 < cx + hw &&
            y1 > cy - hh && y0 < cy + hh) return 1;
    }
    return 0;
}

/* State_Pl_Crouch's Surinuke only applies while standing on a
 * SurinukeHit (GroundLayer 9) one-way edge. */
static int player_on_oneway(void)
{
    float feet = G.py - PL_HH;
    const float *v = G.stage.oneway_seg;
    for (int i = 0; i < G.stage.noneway_seg; i++, v += 4) {
        float x0 = v[0] < v[2] ? v[0] : v[2];
        float x1 = v[0] < v[2] ? v[2] : v[0];
        float y0 = v[1] < v[3] ? v[1] : v[3];
        float y1 = v[1] < v[3] ? v[3] : v[1];
        if (G.px + PL_HW < x0 || G.px - PL_HW > x1) continue;
        float top = y1;
        if (fabsf(feet - top) <= 0.08f) return 1;
        (void)y0;
    }
    return 0;
}

/* The egg-pool water surface is foreground art, not a walkway.  The v5 line
 * follows that lip at about -12.90 over the authored SeiekiField, so the
 * player could stand on the water instead of falling to the field bottom
 * (-13.71).  Only suppress the foreground surface inside the field span and
 * near its top; the rim shelves and the bottom keep their authored floors. */
static int stage2_egg_pool_water_span(float x0, float x1, float feet)
{
    if (G.stage_index != 1) return 0;
    if (x1 < 36.6405f || x0 > 50.1314f) return 0;
    return feet > -13.55f && feet < -12.80f;
}

/* Feet-height query used by the player's support logic.  The foreground
 * walkway is allowed to lift the feet by a small amount because it is a
 * continuous authored surface; raw tiles and one-way edges may only be
 * followed when they are already at/below the feet.  Without that split a
 * low one-way platform above the player could yank her upward when she
 * walked under it, then drop her again on the next frame. */
static float player_floor_top(float x0, float x1, float feet,
                              float max_lift, float max_drop)
{
    if (max_lift < 0.0f) max_lift = 0.0f;
    if (max_drop < 0.0f) max_drop = 0.0f;
    int fg = 0;
    float top = pack_floor_top_ex(&G.stage, x0, x1,
                                  feet + max_lift + 0.001f,
                                  max_drop + max_lift + 0.001f, &fg);
    if (top <= -10000.0f) return top;
    /* Stage 3 uses the authored foreground walkway line with no port-only
     * vertical offset.  Enemies that stand on this same line use
     * stage3_drop_on_player_walkway(). */
    if (fg && stage2_egg_pool_water_span(x0, x1, feet)) {
        /* Drop the water line; the authored bottom and the side rims remain. */
        top = pack_floor_top_raw(&G.stage, x0, x1,
                                 feet + max_lift + 0.001f,
                                 max_drop + max_lift + 0.001f);
        fg = 0;
        if (top <= -10000.0f) return top;
    }
    if (top > feet + max_lift + 0.001f) return -100000.0f;
    if (top > feet + 0.04f && !fg) return -100000.0f;
    return top;
}

/* Breakable props and Enemy15 webs are solid in player_move but are not part
 * of the stage pack.  They can still be stood on (the old vertical branch set
 * on_ground for them); return their top so the new grounded stick does not
 * clear support the frame after a landing.  Type 8 boss-arena walls are
 * authored as solid BoxCollider2D barriers, not one-way platforms. */
static float player_platform_top(float x0, float x1, float feet,
                                 float max_lift, float max_drop)
{
    float best = -100000.0f;
    for (int i = 0; i < G.nprops; i++) {
        Prop *p = &G.props[i];
        if (!p->active || p->type != 4) continue;
        float hw = p->w > 0.01f ? p->w * 0.5f : 0.24f;
        float hh = p->h > 0.01f ? p->h * 0.5f : 0.60f;
        float top = p->y + hh;
        if (x1 > p->x - hw && x0 < p->x + hw &&
            feet >= top - 0.04f &&
            top >= feet - max_drop && top <= feet + max_lift && top > best)
            best = top;
    }
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (!e->active || e->dead || e->id != 15) continue;
        float hw = e->w * 0.42f, hh = e->h * 0.42f;
        float top = e->y + hh;
        if (x1 > e->x - hw && x0 < e->x + hw &&
            feet >= top - 0.04f &&
            top >= feet - max_drop && top <= feet + max_lift && top > best)
            best = top;
    }
    return best;
}

/* One support decision for the player: stage floor (grid, one-way or the
 * authored foreground walkway) and standable prop/web tops are compared, and
 * the highest valid surface wins.  A lower stage floor must not pull her off
 * a breakable wall or web she is already standing on. */
static float player_support_top(float x0, float x1, float feet,
                                float max_lift, float max_drop)
{
    /* The support query is deliberately separate from the body collision:
     * PC uses the 0.010-wide GroundCol, so the player stands at the floor
     * under her centre on a slope.  The fake Udonge uses the same point
     * through fake_udonge_walkway_top(). */
    float floor = player_floor_top(x0, x1, feet, max_lift, max_drop);
    float prop = player_platform_top(x0, x1, feet, max_lift, max_drop);
    return prop > floor ? prop : floor;
}

static float player_support_top_at_foot(float x, float feet,
                                        float max_lift, float max_drop)
{
    return player_support_top(x - PL_FOOT_HW, x + PL_FOOT_HW,
                              feet, max_lift, max_drop);
}

/* PC support is the 0.010-wide GroundCol under the centre.  The Vita body is
 * an AABB, so a falling body can catch the side of a ledge while that narrow
 * point is over air.  This body-width query is used only as a fallback when
 * the point query finds no floor: it lands her on the ledge she is already
 * touching, instead of leaving her in PS_JUMP until she jumps free. */
static float player_body_floor_top(float feet, float max_lift, float max_drop)
{
    /* A narrow foreground ramp can have a hole in the wide span query even
     * while the centre (PC GroundCol) is on the surface.  Sample across the
     * body so the uphill edge is found instead of returning no floor. */
    float best = -10000.0f;
    for (int i = 0; i <= 4; i++) {
        float x = G.px - PL_HW + (2.0f * PL_HW) * (float)i / 4.0f;
        float top = player_support_top(x - 0.025f, x + 0.025f, feet,
                                       max_lift, max_drop);
        if (top > best) best = top;
    }
    return best;
}

/* Stage 3's authored hand-block ledges are taller than a knee: the pictured
 * trench exits over a 0.92 block and the block faces reach about 1.22.  Keep
 * the walk and ledge-catch limits together so they cannot drift apart. */
#define STAGE3_LEDGE_STEP 1.25f

/* Capture pair grounding (owner-requested; deliberately deviates from PC
 * FuckStart, which copies the captor's FuckingCameraPostion every frame with
 * no floor test).
 *
 * A frog can touch the downed player at the top of a jump, so the authored
 * pair art could otherwise start and keep playing in mid-air.  The pair is
 * anchored to the captor root (the H canvas is drawn around it), so the
 * captor is the body that must reach the floor; the player stays pinned to
 * it.  The floor is the highest surface player_move can stand on at the
 * captured player's x: stage grid, one-way edges, the authored foreground
 * walkway, breakable props and webs (see capture_floor_at below).  Position
 * the captor at floor + enemy_foot_offset() so a capture that already
 * started grounded stays exactly where its authored art was. */
#define CAPTURE_FALL_EXTRA 1.25f   /* requested: a little faster than the player */

/* Highest surface under the captured player's feet: the one a fall would
 * meet first.  This uses the same pieces as player_move (raw grid + one-way
 * edges, the v5 foreground walkway, standable props/webs) but compares them
 * directly instead of asking pack_floor_top_ex for a single 30-unit query.
 * With a long drop that helper can prefer a raw cave floor more than 0.6
 * below the foreground lip the player is standing on (measured on Stage 2:
 * walkway -12.892, raw -13.660); the player falls onto the lip, not the cave
 * floor.  The foreground may lift the feet by the capture tolerance, exactly
 * like the player's own step-up support. */
static float capture_floor_at(float x, float feet)
{
    float x0 = x - PL_HW, x1 = x + PL_HW;
    float raw = pack_floor_top_raw(&G.stage, x0, x1, feet + 0.04f, 30.0f);
    if (raw > feet + 0.04f) raw = -100000.0f;
    float fg = pack_foreground_floor_top(&G.stage, x0, x1);
    if (fg > feet + 0.25f || fg < feet - 30.0f) fg = -100000.0f;
    float prop = player_platform_top(x0, x1, feet, 0.25f, 30.0f);
    float floor = raw;
    if (fg > floor) floor = fg;
    if (prop > floor) floor = prop;
    return floor;
}

static float capture_ground_root_y(const Enemy *e)
{
    if (!G.loaded) return -100000.0f;
    float feet = G.py - PL_HH;
    float floor = capture_floor_at(G.px, feet);
    if (floor <= -10000.0f) {
        /* The player can straddle a one-column collider seam.  Probe the
         * nearby walkable columns (same fallback ground_static_enemies uses)
         * so a grab over a seam still lands on a real walkway instead of
         * hanging in air. */
        static const float dxs[] = {-1.2f, -0.8f, -0.4f, 0.4f, 0.8f, 1.2f};
        float best_d = 1e9f;
        for (int k = 0; k < 6; k++) {
            float fl = capture_floor_at(G.px + dxs[k], feet);
            float d = fabsf(fl - feet);
            if (fl > -10000.0f && d < best_d) { best_d = d; floor = fl; }
        }
    }
    if (floor <= -10000.0f) return -100000.0f;   /* no authored floor here */
    return floor + enemy_foot_offset(e);
}

/* Start a capture at its authored origin.  If the captor is already on (or
 * below) the walkway, snap to it immediately; otherwise leave it airborne and
 * capture_settle_ground() drops the pair under gravity.  A missing floor is
 * not treated as ground: the pair keeps falling (and re-probes below itself)
 * instead of being marked settled in mid-air. */
static void capture_begin_ground(Enemy *e)
{
    G.h_floor_y = capture_ground_root_y(e);
    G.h_fall_v = 0.0f;
    G.h_settled = 0;
    if (G.h_floor_y > -10000.0f && e->y <= G.h_floor_y + 0.001f) {
        e->y = G.h_floor_y;
        e->on_ground = 1;
        G.h_settled = 1;
    } else {
        e->on_ground = 0;
    }
}

/* The player's own weight physics is GRAVITY (29.43 u/s^2, Unity -9.81 x
 * gravityScale 3).  Add a small multiplier so the captor visibly pulls her
 * down too, and cap the fall at the same scaled MAX_FALL. */
static void capture_settle_ground(Enemy *e, float dt)
{
    if (G.h_settled) return;
    if (!e) { G.h_settled = 1; return; }
    /* No floor existed under the grab (a seam/gap).  Re-probe under the pair
     * as it falls; this can find a lower walkway instead of pretending the
     * current mid-air point is ground. */
    if (G.h_floor_y <= -10000.0f)
        G.h_floor_y = capture_ground_root_y(e);
    G.h_fall_v -= GRAVITY * CAPTURE_FALL_EXTRA * dt;
    float max_fall = MAX_FALL * CAPTURE_FALL_EXTRA;
    if (G.h_fall_v < -max_fall) G.h_fall_v = -max_fall;
    e->y += G.h_fall_v * dt;
    if (G.h_floor_y > -10000.0f && e->y <= G.h_floor_y) {
        e->y = G.h_floor_y;
        G.h_fall_v = 0.0f;
        G.h_settled = 1;
        e->on_ground = 1;
        return;
    }
    /* Last resort below the authored stage extent: never leave the capture
     * pair falling forever.  This is unreachable on normal walkable stages,
     * where the probe above finds the floor. */
    if (G.loaded && G.h_floor_y <= -10000.0f) {
        float bottom = G.stage.bounds[1] + enemy_foot_offset(e);
        if (e->y < bottom) {
            e->y = bottom;
            G.h_fall_v = 0.0f;
            G.h_settled = 1;
            e->on_ground = 1;
            return;
        }
    }
    e->on_ground = 0;
}

/* Exact PC PolygonCollider2D points from the three authored EmSpiderWeb
 * prefabs in level5.  The roots have a 0.5/0.5 sprite pivot, so these local
 * points sit directly on the runtime sprite centre (e->x, e->y). */
static const float WEB_POLY_1[16][2] = {
    {0.428f, -0.933f}, {-0.150f, -1.186f}, {-0.534f, -0.926f},
    {-1.073f, -0.739f}, {-1.039f, -0.097f}, {-1.231f, 0.423f},
    {-0.682f, 0.737f}, {-0.415f, 1.182f}, {0.094f, 1.140f},
    {0.471f, 1.228f}, {0.658f, 0.876f}, {0.918f, 0.753f},
    {1.117f, 0.084f}, {1.454f, -0.266f}, {1.111f, -0.585f},
    {0.933f, -0.919f},
};
static const float WEB_POLY_2[15][2] = {
    {0.837f, 0.885f}, {1.202f, 0.824f}, {0.443f, -0.007f},
    {0.300f, -1.017f}, {0.339f, -1.099f}, {0.020f, -0.859f},
    {-0.240f, -0.987f}, {-0.532f, -0.755f}, {-1.249f, -0.857f},
    {-0.956f, 0.054f}, {-1.066f, 0.890f}, {-0.699f, 0.846f},
    {-0.333f, 1.028f}, {0.002f, 0.847f}, {0.547f, 0.947f},
};
static const float WEB_POLY_3[8][2] = {
    {1.086f, 0.016f}, {1.382f, -0.493f}, {-0.983f, -1.057f},
    {-0.685f, -0.482f}, {-0.758f, 0.379f}, {-1.165f, 1.053f},
    {-0.143f, 0.852f}, {1.182f, 0.769f},
};

static int web_point_in_poly(const float (*p)[2], int n, float x, float y)
{
    int inside = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float yi = p[i][1], yj = p[j][1];
        if ((yi > y) != (yj > y) &&
            x < (p[j][0] - p[i][0]) * (y - yi) / (yj - yi) + p[i][0])
            inside = !inside;
    }
    return inside;
}

static int web_seg_rect(float ax, float ay, float bx, float by,
                        float x0, float y0, float x1, float y1)
{
    float dx = bx - ax, dy = by - ay;
    float p[4] = { -dx, dx, -dy, dy };
    float q[4] = { ax - x0, x1 - ax, ay - y0, y1 - ay };
    float t0 = 0.0f, t1 = 1.0f;
    for (int i = 0; i < 4; i++) {
        if (fabsf(p[i]) < 0.000001f) {
            if (q[i] < 0.0f) return 0;
        } else {
            float t = q[i] / p[i];
            if (p[i] < 0.0f) {
                if (t > t1) return 0;
                if (t > t0) t0 = t;
            } else {
                if (t < t0) return 0;
                if (t < t1) t1 = t;
            }
        }
    }
    return 1;
}

static int web_poly_rect(const float (*p)[2], int n, float ox, float oy,
                         float x0, float y0, float x1, float y1)
{
    float minx = p[0][0], maxx = p[0][0];
    float miny = p[0][1], maxy = p[0][1];
    for (int i = 1; i < n; i++) {
        if (p[i][0] < minx) minx = p[i][0];
        if (p[i][0] > maxx) maxx = p[i][0];
        if (p[i][1] < miny) miny = p[i][1];
        if (p[i][1] > maxy) maxy = p[i][1];
    }
    if (x1 <= ox + minx || x0 >= ox + maxx ||
        y1 <= oy + miny || y0 >= oy + maxy)
        return 0;
    for (int i = 0; i < n; i++) {
        float vx = ox + p[i][0], vy = oy + p[i][1];
        if (vx >= x0 && vx <= x1 && vy >= y0 && vy <= y1) return 1;
    }
    if (web_point_in_poly(p, n, x0 - ox, y0 - oy) ||
        web_point_in_poly(p, n, x1 - ox, y0 - oy) ||
        web_point_in_poly(p, n, x0 - ox, y1 - oy) ||
        web_point_in_poly(p, n, x1 - ox, y1 - oy))
        return 1;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        if (web_seg_rect(ox + p[i][0], oy + p[i][1],
                         ox + p[j][0], oy + p[j][1],
                         x0, y0, x1, y1))
            return 1;
    }
    return 0;
}

static int web_solid_rect(float x0, float y0, float x1, float y1)
{
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (!e->active || e->dead || e->id != 15) continue;
        const float (*p)[2];
        int n;
        if (e->variant == 3) { p = WEB_POLY_3; n = 8; }
        else if (e->variant == 2) { p = WEB_POLY_2; n = 15; }
        else { p = WEB_POLY_1; n = 16; }
        if (web_poly_rect(p, n, e->x, e->y, x0, y0, x1, y1)) return 1;
    }
    return 0;
}

static float player_slope_follow_drop_step(float step, float flat_drop);

/* Horizontal body test.  The PC running collider is the authored body
 * polygon with its two bottom corners raised to y=0.1; the centre point
 * stays at the feet.  The port's movement body is an AABB, so while running
 * test the raised rectangle and leave the centre to the support/step-up
 * query.  Props, webs and Enemy7 walls stay full-height barriers. */
static int player_move_body_blocked(float x, float feet, int running)
{
    /* A sliding body uses the PC hexagon's raised side corners, so a ramp
     * under the feet cannot block the horizontal slide. */
    float bottom = G.suberu_t > 0 ? PL_SLIDE_BODY_BOTTOM :
                   (running ? PL_RUN_BODY_BOTTOM : 0.0f);
    float top = feet + PL_HH * 2.0f;
    if (pack_aabb_solid_oneway(&G.stage, x - PL_HW, feet + bottom,
                               x + PL_HW, top, 1))
        return 1;
    for (int i = 0; i < G.nprops; i++) {
        Prop *p = &G.props[i];
        if (!p->active || (p->type != 4 && p->type != 8)) continue;
        float hw = p->w > 0.01f ? p->w * 0.5f : 0.24f;
        float hh = p->h > 0.01f ? p->h * 0.5f : 0.60f;
        if (x + PL_HW > p->x - hw && x - PL_HW < p->x + hw &&
            top > p->y - hh && feet < p->y + hh)
            return 1;
    }
    if (web_solid_rect(x - PL_HW, feet, x + PL_HW, top)) return 1;
    if (enemy7_player_wall_solid(x - PL_HW, feet, x + PL_HW, top)) return 1;
    return 0;
}

static void player_move(float dx, float dy)
{
    int running = (G.pstate == PS_RUN && G.on_ground &&
                   !G.crouch && !G.down);
    int sliding = G.suberu_t > 0;
    /* Vertical collision still uses the full body box. */
    #define PROP_SOLID(x0, y0, x1, y1) ({                                      \
        int _hit = 0;                                                          \
        for (int _i = 0; _i < G.nprops; _i++) {                                \
            Prop *_p = &G.props[_i];                                           \
            if (_p->active && (_p->type == 4 || _p->type == 8)) {              \
                float _hw = _p->w > 0.01f ? _p->w * 0.5f : 0.24f;               \
                float _hh = _p->h > 0.01f ? _p->h * 0.5f : 0.60f;               \
                if ((x1) > _p->x - _hw && (x0) < _p->x + _hw &&                 \
                    (y1) > _p->y - _hh && (y0) < _p->y + _hh) { _hit = 1; break; } \
            }                                                                  \
        }                                                                      \
        _hit;                                                                  \
    })
    #define WEB_SOLID(x0, y0, x1, y1) web_solid_rect((x0), (y0), (x1), (y1))
    /* horizontal */
    float old_x = G.px;
    float old_feet = G.py - PL_HH;
    int kept_floor = 0;
    float nx = G.px + dx;
    if (!player_move_body_blocked(nx, G.py - PL_HH, running)) {
        G.px = nx;
    } else if (G.on_ground && !sliding) {
        float max_step = (G.stage_index == 1) ? 0.60f :
                         (G.stage_index == 2) ? STAGE3_LEDGE_STEP : 0.45f;
        /* Use the authored block limit for all Stage 3 grounded movement, not
         * only running, so walking into those faces cannot catch her. */
        float max_rise = (G.stage_index == 1) ? 0.55f :
                         (G.stage_index == 2) ? STAGE3_LEDGE_STEP : 0.24f;
        for (float s = 0.02f; s <= max_step; s += 0.02f) {
            if (!player_move_body_blocked(nx, G.py - PL_HH + s, running)) {
                /* Only climb a surface that is actually under the new
                 * position.  The old loop moved her up by the clearance
                 * amount without checking what was there, so a steep stair
                 * could lift her 0.3-0.4 in one frame and then let the floor
                 * stick move her again.  Stage 2's v5 walkway can sit up to
                 * ~0.47 below the authored step at x68; that is a walk-over,
                 * not a jump.  Stage 3's authored lips reach ~0.4, so it
                 * uses the same 0.45 limit; other stages keep the old
                 * knee-height limit. */
                /* A lip can sit under the body edge while the centre is
                 * still over the lower floor.  While running, query the
                 * whole body span at the raised body bottom so the step-up
                 * finds that lip instead of leaving her straddling it. */
                float target = running
                    ? player_support_top(nx - PL_HW, nx + PL_HW,
                                         G.py - PL_HH + s + PL_RUN_BODY_BOTTOM,
                                         PL_RUN_BODY_BOTTOM, 0.12f)
                    : player_support_top_at_foot(nx, G.py - PL_HH + s,
                                                 0.02f, 0.12f);
                float rise = target - (G.py - PL_HH);
                if (target > -10000.0f && rise >= -0.02f && rise <= max_rise) {
                    G.px = nx;
                    G.py = target + PL_HH;
                    G.pvy = 0.0f;
                    G.on_ground = 1;
                    kept_floor = 1;
                }
                break;
            }
        }
    }
    /* A wall stops a slide; PC's solid body has no walk-up step.  Without
     * this the slope term keeps adding speed while the body is blocked, so
     * the next release of the wall fires her away at the 13 u/s cap. */
    if (sliding && !kept_floor && fabsf(G.px - old_x) < 1e-6f &&
        fabsf(dx) > 1e-6f)
        G.pvx = 0.0f;
    /* While already supported, follow the surface under the new feet.
     * This is what makes ramps and one-way platforms walkable instead of
     * flickering between grounded and falling.  player_support_top uses the
     * same v5 foreground line as the landing/step-up code and includes the
     * authored SurinukeHit edges, so solid slopes, walkway seams and aerial
     * platforms share one height source. */
    if (G.on_ground && fabsf(G.px - old_x) > 1e-4f) {
        /* The v5 walkway can sit ~0.15 above the raw tile.  Verify the old
         * surface was genuinely underfoot, then follow the new one.  The
         * foreground line may rise up to 0.20 in one move step (a walkway
         * transition); raw/one-way surfaces may not lift her from below. */
        float old_floor = player_support_top_at_foot(old_x, old_feet,
                                                     0.04f, 0.12f);
        if (old_floor > -10000.0f && fabsf(old_floor - old_feet) <= 0.10f) {
            float feet = G.py - PL_HH;
            /* Only follow a continuous surface change.  A bigger step is
             * a ledge and must be handled by gravity, not by teleporting.
             * Down slopes can drop more than 0.18 in one sub-step on a slow
             * frame; allow roughly twice the horizontal step, capped so a
             * real ledge still falls. */
            float follow_drop = player_slope_follow_drop_step(G.px - old_x, 0.18f);
            float new_floor = player_support_top_at_foot(G.px, feet,
                                                         0.20f, follow_drop);
            if (new_floor > -10000.0f) {
                /* Do not step up into a solid ceiling.  One-way platform
                 * edges are excluded here; the check is only for real level
                 * geometry, so following a ramp remains valid. */
                if (new_floor <= feet + 0.02f ||
                    !pack_aabb_solid(&G.stage, G.px - PL_HW,
                                     new_floor + 0.02f,
                                     G.px + PL_HW,
                                     new_floor + 1.08f)) {
                    G.py = new_floor + PL_HH;
                    G.pvy = 0.0f;
                    G.on_ground = 1;
                    kept_floor = 1;
                }
            }
        }
    }
    /* vertical */
    float ny = G.py + dy;
    float vbottom = ny - PL_HH;
    int solid_hit;
    if (dy > 0.0f && G.jump_floor_skip) {
        /* PC Player/GroundCol is the 0.010-wide floor contact; the body
         * polygon is a trigger and is not pushed by the floor.  The port's
         * body box is solid, so on any ramp its uphill corner used to cancel
         * every ground jump.  While the ground jump is rising, sweep only
         * the new head band: floor tiles under the feet cannot stop the
         * rise, but a ceiling above the head still does.  Walls stay blocked
         * by the horizontal body test, as before. */
        solid_hit = pack_aabb_solid(&G.stage, G.px - PL_HW,
                                    G.py + PL_HH, G.px + PL_HW,
                                    ny + PL_HH);
    } else {
        solid_hit = pack_aabb_solid(&G.stage, G.px - PL_HW, vbottom,
                                    G.px + PL_HW, ny + PL_HH);
    }
    if (dy > 0.0f && G.jump_floor_skip)
        dbg_log("JUMPMOVE t=%.3f px=%.3f feet=%.3f vbot=%.3f solid=%d pvy=%.2f on=%d",
                (double)G.time, (double)G.px, (double)(G.py - PL_HH),
                (double)vbottom, solid_hit, (double)G.pvy, G.on_ground);
    float ow_top = -100000.0f;
    int ow_land = 0;
    if (dy < 0.0f && G.drop_t <= 0.0f) {
        ow_land = pack_oneway_land(&G.stage, G.px - PL_FOOT_HW,
                                   G.px + PL_FOOT_HW,
                                   G.py - PL_HH, ny - PL_HH, &ow_top);
    }
    if (!solid_hit && !ow_land &&
        !PROP_SOLID(G.px - PL_HW, ny - PL_HH, G.px + PL_HW, ny + PL_HH) &&
        !WEB_SOLID(G.px - PL_HW, ny - PL_HH, G.px + PL_HW, ny + PL_HH) &&
        !enemy7_player_wall_solid(G.px - PL_HW, ny - PL_HH,
                                  G.px + PL_HW, ny + PL_HH)) {
        if (!(kept_floor && dy <= 0.0f)) {
            G.py = ny;
            if (dy < 0) G.on_ground = 0;
        }
    } else {
        if (dy < 0) {
            /* A vertical sweep stops as soon as the body overlaps a tile,
             * which can leave the feet several centimetres inside it.  Snap
             * to the highest valid surface at/below the previous feet (the
             * foreground walkway included); otherwise the next frame starts
             * embedded and the horizontal step-up/floor-follow code sees a
             * different height, producing a one- or two-frame catch. */
            float prev_feet = G.py - PL_HH;
            float fall = prev_feet - (ny - PL_HH);
            if (fall < 0.0f) fall = 0.0f;
            float top = player_support_top_at_foot(G.px, prev_feet,
                                                   0.01f, fall + 0.04f);
            if (top > -10000.0f) G.py = top + PL_HH;
            else if (ow_land && !solid_hit) G.py = ow_top + PL_HH;
            G.on_ground = 1;
        }
        G.pvy = 0;
    }
    #undef WEB_SOLID
    #undef PROP_SOLID
}

/* Keep the player's feet on the highest solid surface under them.  This
 * catches fast falls that would otherwise step across a thin one-way floor
 * and puts the spawn exactly on the ledge instead of a fraction inside it. */
static void settle_player_on_floor(float max_drop, float max_lift)
{
    if (!G.loaded || !G.stage.grid || G.stage.gw <= 0) return;
    float feet = G.py - PL_HH;
    /* Most callers use zero or a sub-cell lift.  The grounded recovery path
     * allows a slightly larger authored-walkway correction; player_floor_top
     * still caps raw/one-way lifts at 0.04, and the ceiling test below keeps
     * the correction from pushing her into an overhang. */
    if (max_lift < 0.0f) max_lift = 0.0f;
    float top = player_support_top_at_foot(G.px, feet, max_lift, max_drop);
    if (top > -10000.0f) {
        /* pack_floor_top_ex lets the foreground walkway sit up to 6 cm
         * outside its query window.  That skirt is useful for following a
         * seam while grounded, but the damage-state catch must not spend more
         * than its 1 cm budget: the walkway skirt was snapping the descending
         * WhiteMon launch 12 cm down and ending it four frames early. */
        if (G.pstate == PS_DAMAGE && top < feet - max_drop - 0.001f) return;
        /* Never lift the standing body into a solid ceiling.  This applies
         * both to normal landings and to the small grounded recovery lift. */
        if (top > feet + 0.001f &&
            pack_aabb_solid(&G.stage, G.px - PL_HW, top + 0.02f,
                            G.px + PL_HW, top + 1.08f))
            return;
        G.py = top + PL_HH;
        if (G.pvy < 0.0f) G.pvy = 0.0f;
        G.on_ground = 1;
    }
}

/* ------------------------------------------------------------------------- */
/* PC combat / down / H implementation                                       */
/* ------------------------------------------------------------------------- */

/* Distance from the sprite centre down to the foot point for the dynamic
 * enemies that use gravity.  Static hazards keep their authored PC centres
 * and do not pass through this function. */
static float enemy_foot_offset(const Enemy *e)
{
    /* Sprite pivots from the authored prefabs.  The packed sprite centre is
     * (0.5 - pivotY) * h above the prefab root, so the same value is the
     * distance from the centre back down to the point the animation stands
     * on.  The old half-height default made red slimes, white creatures,
     * spiders and fake Udonge float above the walkway by up to 0.7 units. */
    switch (e->id) {
    case 1:  return e->h * 0.44f;     /* pivot 0.06 */
    case 2:  return e->h * 0.37f;     /* pivot 0.13 */
    case 3:  return e->h * 0.42f;     /* pivot 0.08 */
    case 6:  return e->h * 0.08f;     /* leech 14 visible bottom is pivot 0.42 */
    case 9:  return e->h * 0.42f;     /* red slime pivot 0.08 */
    case 10: return e->h * 0.254888f; /* white creature pivot 0.245112 */
    case 11: return e->h * 0.388883f; /* spider pivot 0.111117 */
    case 12: return e->h * 0.38f;     /* Boss2 pivot 0.12 */
    case 13: return e->h * 0.47f;     /* fake Udonge pivot 0.03 */
    default: return e->h * 0.50f;
    }
}

/* Stage2Boss.BossEndEffect: BossCollect.View.transform.position + (0,0.8,0).
 * The packed Boss2 sprite centre is 0.38 * height above that view root. */
static float boss2_effect_y(const Enemy *e)
{
    return e->y - e->h * 0.38f + 0.8f;
}

static int enemy_should_ground(int id);

/* Stage 3's fake-Udonge pop points sit above raised backdrop ledges.  Use
 * the foreground walkway line at the clone's own x; only if that pack has no
 * foreground floor, fall back to the player's support rule. */
static float fake_udonge_walkway_top(float x, float feet)
{
    /* Keep the authored foreground walkway at the clone's own x: Stage 3's
     * raw grid also contains raised backdrop ledges above the pop points.
     * Sample it at the PC player's 0.010-wide GroundCol, not the 0.26 body
     * width; the wide span picked the uphill side of slopes and ledges and
     * visibly lifted the clone. */
    float fg = pack_foreground_floor_top(&G.stage, x - PL_FOOT_HW,
                                         x + PL_FOOT_HW);
    if (fg > -10000.0f) {
        /* The raw floor can sit a few centimetres above the foreground line
         * (x61.69: -1.924 vs -1.984) and the player then stands on that raw
         * surface.  Use it when it is within a small band of the foreground,
         * but reject the raised backdrop ledges metres above the walkway. */
        float ps = player_floor_top(x - PL_FOOT_HW, x + PL_FOOT_HW,
                                    fg + 0.10f, 0.10f, 0.60f);
        if (ps > -10000.0f && ps <= fg + 0.12f) return ps;
        return fg;
    }
    return player_floor_top(x - PL_FOOT_HW, x + PL_FOOT_HW,
                            feet + 0.06f, 1.0f, 30.0f);
}

/* A dash must not walk into a foreground step taller than the player's
 * 0.24 step-up: enemy_move_x() only tests the stage grid, and Stage 3's
 * walkway line has near-vertical steps with no grid cell behind them. */
static int fake_udonge_step_blocked(const Enemy *e, float nx)
{
    float feet = e->y - enemy_foot_offset(e);
    float top = fake_udonge_walkway_top(nx, feet);
    return top > -10000.0f && top > feet + 0.24f;
}

/* Enemy 1 uses the same authored walkway floor query while its DrawNear
 * crawl is moving along the floor. */
static int enemy_uses_walkway_floor(int id)
{
    return id == 1 || enemy_should_ground(id);
}

/* A moving enemy must stand on the same narrow floor span as the player, not
 * on a nearby background ledge picked up by its wider combat collider. */
static int enemy_uses_foot_floor(const Enemy *e)
{
    return e->id == 13 || (e->id == 11 && e->variant == 2);
}

static float enemy_floor_half_width(const Enemy *e, float body_hw)
{
    /* The fake Udonge and the two scoped hopper spiders follow the player's
     * point foot.  Other walkway enemies keep their previous player-width
     * query. */
    if (enemy_uses_foot_floor(e)) return PL_FOOT_HW;
    return enemy_uses_walkway_floor(e->id) ? PL_HW : body_hw;
}

/* Dynamic enemies must use the same support rule as the player.  The old
 * pack_floor_top()/foreground-only queries could pick the lower egg foreground
 * under Stage 2's pool even when the authored floor was above it, so a spider
 * or red slime sank into the egg art while Udonge stood on the higher surface.
 * player_floor_top() keeps the raw/one-way floor when the foreground line is
 * below it and applies the same 0.04 raw step-up cap as the player. */
static float enemy_floor_top_at(const Enemy *e, float x, float feet,
                                float max_lift, float max_drop)
{
    float hw = enemy_floor_half_width(e, e->w * 0.5f);
    return player_floor_top(x - hw, x + hw, feet, max_lift, max_drop);
}

/* Stage 3 lowers only the foreground player walkway.  An enemy is on that
            * walkway when its support matches the foreground line within the player's
      * 0.60-unit walkway band.  Snap it to that authored line; ledges and
      * floors outside the band are left alone. */
static float stage3_drop_on_player_walkway(float top, float x, float hw)
{
    if (G.stage_index != 2 || top <= -10000.0f) return top;
    float fg = pack_foreground_floor_top(&G.stage, x - hw, x + hw);
    if (fg > -10000.0f && fg >= top - 0.005f && fg <= top + 0.60f)
        return fg;
    return top;
}

static int enemy_should_ground(int id)
{
    switch (id) {
    case 1: case 2: case 3: case 6: case 9: case 10: case 11: case 12: case 13:
        return 1;
    default:
        return 0;
    }
}

/* Static prefabs use the authored centre and are snapped once at stage load;
 * they do not use gravity.  Enemy7 must be in this pass but not in the dynamic
 * gravity predicate. */
static int enemy_should_static_ground(int id)
{
    /* Enemy5 (worm nest/gas rock) and Enemy8 (floor tentacle beds) are
     * static PC prefabs too.  They were omitted here, so the authored
     * transform was drawn unchanged and neither the walkway alignment nor
     * the requested 2 px sink ever ran. */
    return enemy_should_ground(id) || id == 5 || id == 7 || id == 8;
}

static void enemy_dims(Enemy *e)
{
    e->w = e->boss ? 2.2f : 0.8f;
    e->h = e->boss ? 2.4f : 0.9f;
    if (e->id == 13) {
        /* udonge_enemy 0: 242x152 px at 100 PPU.  The fake-Udonge pop points
         * spawn from the actor bank and have no stage char entry. */
        e->w = 2.42f;
        e->h = 1.52f;
    }
    int ctex; float cw, ch;
    if (pack_char(&G.stage, e->id, &ctex, &cw, &ch)) {
        if (cw > 0.05f) e->w = cw;
        if (ch > 0.05f) e->h = ch;
    }
}

static Enemy *spawn_enemy_at(int eid, float x, float y)
{
    if (G.nenemies >= MAX_ENEMIES) return NULL;
    const EnemyStat *st = stat_for(eid);
    if (!st) return NULL;
    Enemy *e = &G.enemies[G.nenemies];
    memset(e, 0, sizeof(*e));
    e->id = eid;
    e->x = x;
    e->y = y;
    e->maxhp = e->hp = enemy_hp_with_boss_bonus(st->hp, st->boss, eid);
    e->boss = st->boss;
    e->active = 1;
    e->gameover = st->gameover ? st->gameover : default_gameover_for(eid);
    e->spawner = -1;
    e->dir = (G.px < x) ? -1 : 1;
    if (eid == 4) e->dir = 1;   /* Boss1 prefab SpriteRenderer.flipX = false */
    if (eid == 12) e->dir = -1; /* Boss 2 prefab faces left at localScale +1 */
    e->home_x = e->x;
    e->on_ground = 0;
    if (eid == 4) e->spawn_cd = 100;    /* Boss1 popArmPopFlame */
    if (eid == 5) e->spawn_cd = 120;    /* Enemy5Data.WarmOutFlame */
    if (eid == 13) {
        /* Stage3_UdongePopPoint disables bodyHitCollider for one second and
         * GameSceneBase starts State_NUdonge_Jump immediately (default
         * JumpPower 200, JumpAftFlame 60). */
        e->spawn_cd = 60;
        e->ai_state = 3;
        e->phase = 8;                 /* initial jump waits 60 after landing */
        e->vy = 4.0f;
    }
    enemy_dims(e);
    if (eid == 7) {                   /* runtime-spawned pillar: one 120 HP core */
        e->core_count = 1;
        e->core_hp[0] = E7_CORE_HP;
        e->core_alive[0] = 1;
        e->maxhp = e->hp = E7_CORE_HP;
        e->w = 1.42f;
        e->h = 3.95f;
    }
    enemy_fit_art(e);
    if (eid == 13) {
        /* Stage3_UdongePopPoint spawns at its transform, which is the sprite
         * pivot: udonge_enemy 0 is 242x152 with pivot (0.600, 0.030).  The
         * port draws and collides on the sprite centre, so shift by the
         * pivot-to-centre delta of the fitted frame.  Without this the body
         * began ~0.7 inside the walkway and the AABB gravity branch froze it
         * there instead of dropping it onto the floor. */
        e->x -= (0.600f - 0.5f) * e->w;
        e->y += (0.5f - 0.030f) * e->h;
        /* Stage 3's pop points sit above raised backdrop ledges.  Spawn on
         * the foreground walkway at the clone's own x instead of the generic
         * floor query, which can choose a raised art ledge over the walkway.
         * Leave on_ground clear: the authored spawn jump starts immediately. */
        float top = fake_udonge_walkway_top(e->x, e->y - enemy_foot_offset(e));
        if (top > -10000.0f) {
            e->y = top + enemy_foot_offset(e);
            e->on_ground = 0;
        }
        e->home_x = e->x;
        e->dir = (G.px < e->x) ? -1 : 1;
    }
    G.nenemies++;
    if (e->boss) G.boss_alive = 1;
    return e;
}

static void enemy_se(const char *name)
{
    if (name && name[0]) audio_play_se(name);
}

/* PC states set localScale from the sign of (player.x - enemy.x) every
 * update.  When the player stands almost on top of the enemy that sign
 * alternates between frames and the sprite visibly strobes left/right.  Keep
 * a small deadband so facing (and walk direction) stays latched until the
 * player is clearly on the other side. */
static void enemy_face_toward(Enemy *e, float target_x)
{
    float dx = target_x - e->x;
    if (dx > 0.12f) e->dir = 1;
    else if (dx < -0.12f) e->dir = -1;
}

/* Distance between audible footsteps for each walking NPC.  The authored
 * walk clips carry no PlaySe events, so the game's only footstep SE (the one
 * Udonge's Run clip fires) is tied to the distance each walk animation
 * covers instead of a separate fixed timer.  Non-walkers return 0. */
static float enemy_walk_step_dist(int id)
{
    switch (id) {
    case 1:  return 0.58f;   /* tentacle DrawNear */
    case 3:  return 0.50f;   /* blue slime */
    case 6:  return 0.63f;   /* worm leech_walk */
    case 9:  return 0.50f;   /* red slime: PC Stand loop is 0.5 s at 1 u/s */
    case 11: return 1.10f;   /* spider_walk: 0.5 s at 2.25 u/s */
    default: return 0.0f;
    }
}

static void enemy_walk_step(Enemy *e, float moved)
{
    float step = enemy_walk_step_dist(e->id);
    if (step <= 0.0f || moved <= 0.0001f) return;
    e->step_t += moved;
    if (e->step_t < step) return;
    e->step_t = fmodf(e->step_t, step);
    /* A monster that is walking far off-screen must not add voices to the
     * mix; its accumulator still keeps the cadence in sync when it arrives.
     * Use both axes: Stage 2 has overlapping cave levels, so an X-only test
     * would play a full-volume step from a walker directly above or below. */
    {
        float dx = G.px - e->x;
        float dy = G.py - e->y;
        if (dx * dx + dy * dy <= 12.0f * 12.0f) enemy_se("Fot_Step");
    }
}

static void enemy_move_x(Enemy *e, float dx)
{
    /* EnemyStateBase.MoveCharaX: MoveOffFlame is decremented once per call
     * and suppresses the authored walk/charge for that frame. */
    if (e->move_off > 0) {
        e->move_off--;
        return;
    }
    if (dx == 0.0f) return;
    float nx = e->x + dx;
    /* Move against the authored body collider, not the sprite rect.  The new
     * worm is 2.45x2.76 visually but its PC body is only 0.321x0.200; using
     * the canvas for the probe made it reverse at gaps it can walk through. */
    float bcx, bcy, hw, hh;
    enemy_hitbox(e, &bcx, &bcy, &hw, &hh);
    /* Keep the horizontal probe above the foot contact point.  The body
     * trigger can extend below the authored root (worm, white creature, red
     * slime, spider), so using its AABB bottom made the floor itself count as
     * a wall and stopped those walkers. */
    float foot_off = enemy_uses_walkway_floor(e->id) ? enemy_foot_offset(e) : hh;
    float bottom = e->y - foot_off + ENEMY_WALK_GROUND_PROBE;
    float top = bcy + hh;
    if (top < bottom + 0.05f) top = bottom + 0.05f;
    float old_x = e->x;
    if (!pack_aabb_solid(&G.stage, nx - hw, bottom, nx + hw, top)) {
        e->x = nx;
    }
    enemy_walk_step(e, fabsf(e->x - old_x));
    /* PC EnemyStateBase.MoveCharaX only writes rigidbody velocity; it never
     * flips localScale on a wall.  Facing stays owned by the behavior state
     * (walk deadband / attack entry / lash loop boundary). */
}

static void enemy_gravity_g(Enemy *e, float dt, float gravity)
{
    e->vy -= gravity * dt;
    if (e->vy < -12.0f) e->vy = -12.0f;
    float ny = e->y + e->vy * dt;
    float bcx, bcy, hw, hh;
    enemy_hitbox(e, &bcx, &bcy, &hw, &hh);
    float body_dy = bcy - e->y;
    /* The floor point is the authored art pivot, not the smaller combat
     * hitbox.  Using 0.35*h here made tall nests/pillars settle with their
     * visible base sunk into the ground. */
    float foot_off = enemy_uses_walkway_floor(e->id) ? enemy_foot_offset(e) : hh;
    float feet = e->y - foot_off;
    float top = (e->vy <= 0.0f) ?
        enemy_floor_top_at(e, e->x, feet, 0.04f, 0.55f) :
        -100000.0f;
    if (top > -10000.0f) {
        /* Put the body back on the surface instead of stopping it inside the
         * floor.  This is what kept worms and frogs hovering at their spawn
         * height when the authored transform was a little above the ledge. */
        e->y = top + foot_off;
        e->vy = 0;
        e->on_ground = 1;
        return;
    }
    if (e->id == 2 && e->vy > 0.0f) {
        /* The frog's jump force lifts it off the floor.  The generic "any
         * body overlap is ground" fallback grounded it again on takeoff when
         * it stood flush with the floor, which canceled the jump.  Keep the
         * upward move and only stop at a real ceiling. */
        /* Check only a narrow strip above the head for a real ceiling.  A
         * full-body probe also caught a wall or the floor beside the frog and
         * stopped the upward move, which left the frog locked to the floor. */
        if (pack_aabb_solid(&G.stage, e->x - hw * 0.5f,
                            ny + body_dy + hh,
                            e->x + hw * 0.5f,
                            ny + body_dy + hh + 0.05f)) {
            e->vy = 0.0f;
            e->on_ground = 0;
        } else {
            e->y = ny;
            e->on_ground = 0;
        }
        return;
    }
    /* Boss 2's jump target is the authored jump-point root.  Its tall body
     * can overlap the ceiling platform above that point, and the generic
     * "any solid overlap is ground" fallback then froze it at the jump apex
     * (the spider stayed above the room and never came down).  The boss has
     * a real floor query; let it fall through ceiling overlaps instead. */
    if (e->id == 12) {
        e->y = ny;
        e->on_ground = 0;
        return;
    }
    if (pack_aabb_solid(&G.stage, e->x - hw, ny + body_dy - hh,
                        e->x + hw, ny + body_dy + hh)) {
        e->vy = 0;
        e->on_ground = 1;
    } else {
        e->y = ny;
        e->on_ground = 0;
    }
}

static void enemy_gravity(Enemy *e, float dt)
{
    enemy_gravity_g(e, dt, 9.81f);
}

/* Stage 2's spiders are authored under a hinge on the stage's ceiling/webs.
 * Their body can overlap a solid cell at the spawn height, which made the
 * generic body-AABB gravity mark them grounded without moving them: they
 * then walked in mid-air.  Use the same raw-vs-foreground support rule as the
 * player, so a spider settles on the authored walkway instead of the lower
 * egg foreground; only if that query finds nothing does the raw floor apply. */
static void enemy_gravity_walkway(Enemy *e, float dt)
{
    e->vy -= 9.81f * dt;
    if (e->vy < -12.0f) e->vy = -12.0f;
    float foot = enemy_uses_walkway_floor(e->id) ?
                 enemy_foot_offset(e) : e->h * 0.5f;
    float feet = e->y - foot;
    float ny = e->y + e->vy * dt;
    float new_feet = ny - foot;
    /* Use the player's support rule.  Stage 2's spawn heights are 0.7-3.9
     * units above the walkway and their webs are baked as one-way cells; the
     * old foreground-only query picked the lower egg lip and sank them. */
    float top;
    if (e->id == 13) {
        /* The fake Udonge pop points sit above raised background ledges.
         * Use the foreground walkway line so the clone lands on the player's
         * walkway, not the raised art.  Spawn_enemy_at() starts it there; this
         * keeps a jump or knockback returning to the same surface. */
        top = fake_udonge_walkway_top(e->x, feet);
    } else {
        top = enemy_floor_top_at(e, e->x, feet, 0.04f, 12.0f);
    }
    if (e->id == 13 && e->on_ground && top > -10000.0f) {
        /* Match the player's continuous slope follow.  A dashing clone moves
         * horizontally before this query, so without the snap it starts a tiny
         * free fall every frame on a descending slope and visibly floats above
         * the walkway.  A larger drop stays a real ledge and falls normally.
         * Do not snap a grounded clone up a tall foreground step: keep it at
         * the foot of the step until its body can clear it. */
        if (feet - top >= -0.24f && feet - top <= 0.24f) {
            e->y = top + foot;
            e->vy = 0.0f;
            e->on_ground = 1;
        } else if (top > feet + 0.24f) {
            e->y = feet + foot;
            e->vy = 0.0f;
            e->on_ground = 1;
        } else {
            e->y = ny;
            e->on_ground = 0;
        }
        return;
    }
    if (top > -10000.0f && new_feet <= top) {
        e->y = top + foot;
        e->vy = 0.0f;
        e->on_ground = 1;
    } else {
        e->y = ny;
        e->on_ground = 0;
    }
}

/* State_Spider_walk moves with MoveCharaX(airGoFlg:true), whose rigidbody
 * follows the walkway instead of stopping at a rising tile edge.  The
 * generic horizontal probe has no step-up, so a grounded spider used to jam
 * against every slope/step in the floor.  When the normal step is blocked,
 * lift it onto a nearby supported surface.  Small drops are snapped here;
 * only a drop deeper than the snap limit starts a fall, which
 * enemy_gravity_walkway then handles. */
static void enemy_spider_climb_x(Enemy *e, float dx)
{
    if (dx == 0.0f) return;
    /* MoveCharaX is suppressed while MoveOffFlame is counting down after a
     * hit.  That intentionally leaves x unchanged; it is not a wall. */
    int stunned = e->move_off > 0;
    float old_x = e->x;
    enemy_move_x(e, dx);
    if (stunned) return;

    float foot = enemy_foot_offset(e);
    float nx = e->x + dx;
    float top = enemy_floor_top_at(e, e->x, e->y - foot + 0.01f,
                                   0.20f, 0.60f);
    if (top <= -10000.0f) return;
    float delta = top - (e->y - foot);

    if (fabsf(e->x - old_x) > 1e-4f) {
        /* MoveCharaX follows walkway height.  Snap small up/down steps so a
         * descending slope does not alternate walking and free-fall frames. */
        if (delta >= -0.40f && delta <= 0.40f) {
            if (delta > 0.02f) {
                float bcx, bcy, bhw, bhh;
                enemy_hitbox(e, &bcx, &bcy, &bhw, &bhh);
                if (pack_aabb_solid(&G.stage, e->x - bhw, top + 0.02f,
                                    e->x + bhw, bcy + bhh + delta))
                    return;
            }
            e->y = top + foot;
            e->vy = 0.0f;
            e->on_ground = 1;
        }
        return;
    }

    /* Blocked while grounded: find the *first* supported surface above the
     * feet, not the highest one in a 3.2-unit box.  A high ceiling's top
     * would otherwise win and pop the spider through it.  The current-column
     * guard rejects a ceiling directly overhead; a real ledge leaves that
     * column open and only the target body box has to fit. */
    float feet = e->y - foot;
    top = -100000.0f;
    for (float h = 0.05f; h <= 3.20f; h += 0.05f) {
        float probe = pack_floor_top_raw(&G.stage, nx - PL_HW, nx + PL_HW,
                                         feet + h + 0.04f, 0.08f);
        if (probe > feet + h - 0.06f && probe <= feet + h + 0.06f) {
            top = probe;
            break;
        }
    }
    if (top <= -10000.0f) return;
    delta = top - feet;
    if (!e->on_ground || delta <= 0.02f || delta > 3.20f) return;
    float bcx, bcy, bhw, bhh;
    enemy_hitbox(e, &bcx, &bcy, &bhw, &bhh);
    if (pack_aabb_solid(&G.stage, e->x - bhw, feet + 0.02f,
                        e->x + bhw, bcy + bhh + delta))
        return;
    if (pack_aabb_solid(&G.stage, nx - bhw, top + 0.02f,
                        nx + bhw, bcy + bhh + delta))
        return;
    e->x = nx;
    e->y = top + foot;
    e->vy = 0.0f;
    e->on_ground = 1;
}

/* State_Pl_Attack/JumpAtk set the enemy Rigidbody2D velocity directly.  The
 * following frames keep that velocity while MoveOffFlame blocks the state's
 * MoveCharaX, so reproduce the ballistic part until it lands or the window
 * expires. */
static int enemy_is_immovable(int id);

static void enemy_knockback_step(Enemy *e, float dt)
{
    if (enemy_is_immovable(e->id)) {
        e->knock_t = 0;
        e->knock_vx = e->knock_vy = 0.0f;
        return;
    }
    if (e->knock_t <= 0) return;
    float nx = e->x + e->knock_vx * dt;
    float bcx, bcy, hw, hh;
    enemy_hitbox(e, &bcx, &bcy, &hw, &hh);
    float knock_foot = enemy_uses_walkway_floor(e->id) ? enemy_foot_offset(e) : hh;
    float bottom = e->y - knock_foot + ENEMY_WALK_GROUND_PROBE;
    float probe_top = bcy + hh;
    if (probe_top < bottom + 0.05f) probe_top = bottom + 0.05f;
    if (!pack_aabb_solid(&G.stage, nx - hw, bottom, nx + hw, probe_top))
        e->x = nx;
    else
        e->knock_vx = 0.0f;

    e->knock_vy -= 9.81f * dt;
    float ny = e->y + e->knock_vy * dt;
    float foot_off = enemy_uses_walkway_floor(e->id) ? enemy_foot_offset(e) : hh;
    float feet = e->y - foot_off;
    float top = (e->knock_vy <= 0.0f) ?
        enemy_floor_top_at(e, e->x, feet, 0.04f, 0.55f) :
        -100000.0f;
    if (top > -10000.0f) {
        e->y = top + foot_off;
        e->knock_vy = 0.0f;
        e->on_ground = 1;
    } else {
        enemy_hitbox(e, &bcx, &bcy, &hw, &hh);
        float body_dy = bcy - e->y;
        if (pack_aabb_solid(&G.stage, e->x - hw, ny + body_dy - hh,
                            e->x + hw, ny + body_dy + hh)) {
            e->knock_vy = 0.0f;
            e->on_ground = 1;
        } else {
            e->y = ny;
            e->on_ground = 0;
        }
    }
    e->knock_t--;
}

/* The prefab transforms of static hazards (tentacles, nests, the Enemy7
 * pillar and floor beds) are sprite centres, not feet.  The converter fixes
 * small authored offsets, but a runtime pass guarantees they start on the
 * collision floor even for data from an older conversion. */
static void ground_static_enemies(void)
{
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->dead || !e->active || e->boss) continue;
        if (!enemy_should_static_ground(e->id)) continue;
        /* A hanging spider is held by its HingeJoint2D at the authored
         * height.  Snapping it onto a floor during load removed the PC drop
         * ambush; the floor below x58.170 is 2.2 units down, so a generic
         * gravity settle would also miss it. */
        if (e->id == 11 && e->variant == 1) continue;
        if (e->id == 9) {
            /* Snap the red slime to the same player-walkway surface, not the
             * lower egg foreground.  The authored centre at x40 leaves the
             * visible body about 0.17 above the packed shelf, which reads as
             * floating over the foreground lip.  char9's base frame is
             * 126x111 at 100 PPU with a 2 px transparent bottom margin and is
             * scaled to 2.31 world units, so its visible art bottom is 1.1134
             * below the sprite centre (0.143 below the collision-foot pivot).
             * Align that visible bottom, not the invisible pivot, with the
             * player's walkway; player_floor_top() keeps the raw shelf and
             * avoids the old 0.56 snap into the foreground art. */
            float foot = enemy_foot_offset(e);
            float art_bottom = foot + 0.1432f;
            float top = enemy_floor_top_at(e, e->x, e->y - art_bottom,
                                           0.04f, 0.55f);
            if (top > -10000.0f) e->y = top + art_bottom;
            e->on_ground = 1;
            continue;
        }
        if (e->id == 7) {
            /* PC Enemy7 is a floor pillar.  Its 3.95-unit body has a 0.04
             * transparent bottom margin and the sprite-centre conversion adds
             * 1.699, so the visible art bottom sits at y - 1.935.  The v5
             * probe finds the raw authored surface below the packed centre.
             * raw + 1.645 puts the visible alpha bottom 0.29 under that
             * surface (the old 1.845 left it 0.09 under and flush with the
             * mushroom bed at x61).  This is deliberately deeper than the
             * PC root because the port's foreground bed at the three posts
             * sits below the v5 walkway line; the extra 0.20 buries the lower
             * blob in the visible bed instead of leaving a four-pixel gap.
             * Probe per post because the three pillars stand at different
             * authored heights. */
            /* Use the same walkway-aware query as the player so a foreground
             * lip cannot pull the pillar off the requested player walkway. */
            float floor = pack_floor_top_ex(&G.stage, e->x - PL_HW,
                                            e->x + PL_HW, e->y - 2.0f, 4.0f,
                                            NULL);
            if (floor > -10000.0f) {
                floor = stage3_drop_on_player_walkway(floor, e->x, PL_HW);
                e->y = floor + 1.645f;
            }
            e->on_ground = 1;
            continue;
        }
        /* Scoped hopper spiders use the player's point foot.  Other static
         * enemies keep the previous player-width query; widening a tentacle
         * bed sample picked up a narrow higher ledge the player cannot stand
         * on, which made the floor tentacles hover above her line. */
        float hw = enemy_uses_foot_floor(e) ? PL_FOOT_HW : PL_HW;
        float foot = enemy_foot_offset(e);
        float authored_y = e->y;
        float base = e->y - foot;
        if (e->id == 5 || e->id == 8) {
            /* Enemy5/8 are static PC prefabs.  Their authored centre is just
             * above the walkway, so probe down from that centre instead of
             * from the transparent canvas bottom (which sat below the upper
             * ledge and snapped the nest to the lower cave). */
            float top = pack_floor_top_raw(&G.stage, e->x - hw, e->x + hw,
                                           authored_y + 0.06f, 1.60f);
            if (top <= -10000.0f) {
                /* A spawn can straddle a one-column collider gap.  Probe the
                 * nearby walkable columns before giving up on the exact
                 * visible-base placement. */
                static const float dxs[] = {-1.2f, -0.8f, -0.4f, 0.4f, 0.8f, 1.2f};
                float best_d = 1e9f;
                for (int k = 0; k < 6; k++) {
                    float fl = pack_floor_top_raw(&G.stage,
                                                  e->x + dxs[k] - hw,
                                                  e->x + dxs[k] + hw,
                                                  authored_y + 0.06f, 1.60f);
                    float d = fabsf(fl - authored_y);
                    if (fl > -10000.0f && d < best_d) { best_d = d; top = fl; }
                }
            }
            if (top > -10000.0f) {
                /* Align the visible alpha bottom, not the padded 245x276
                 * canvas.  leech 0 has 115 px of transparent padding below
                 * its drawing; tentacle_floor has none.  The resulting
                 * visible base sits exactly FLOOR_PROP_SINK under the
                 * player walkway. */
                float pad = (e->id == 5) ? 1.15f : 0.0f;
                top = stage3_drop_on_player_walkway(top, e->x, hw);
                e->y = top + e->h * 0.5f - pad - FLOOR_PROP_SINK;
                e->on_ground = 1;
                continue;
            }
            /* No collision cell at all: retain the authored composition and
             * still apply the requested 2 px offset instead of falling into
             * the generic foreground-floor path. */
            {
                float pad = (e->id == 5) ? 1.15f : 0.0f;
                float authored_visible_bottom = authored_y - e->h * 0.5f + pad;
                e->y = authored_visible_bottom + e->h * 0.5f - pad - FLOOR_PROP_SINK;
            }
            e->on_ground = 0;
            continue;
        }
        /* Search from just above the authored foot, not from the top of a
         * tall sprite.  A tentacle bed or nest can be 1-2 units below the new
         * foreground shelf; a pillar is nearly 4 units tall, so starting at
         * its art top would snap it onto a ceiling/upper platform far above
         * the room it belongs to.  These limits cover the measured shelf lift
         * while rejecting distant ledges. */
        float lift;
        switch (e->id) {
        case 1:  lift = 1.40f; break;   /* opening tentacle sits on the start lip */
        case 5:  lift = 2.20f; break;   /* nest body must reach the walk lip */
        case 8:  lift = 1.40f; break;   /* tentacle beds */
        case 2:  lift = 0.80f; break;
        case 3:  lift = 0.90f; break;
        default: lift = 0.60f; break;
        }
        /* The floor tentacle beds and worm nests are composed against the
         * collision walkway the player stands on, not the foreground lip.
         * Enemy7 is also a floor-standing pillar. */
        int raw_floor = (e->id == 7 || e->id == 5 || e->id == 8);
        float top = raw_floor
            ? pack_floor_top_raw(&G.stage, e->x - hw, e->x + hw,
                                 base + lift, lift + 1.5f)
            : pack_floor_top(&G.stage, e->x - hw, e->x + hw,
                             base + lift, lift + 1.5f);
        if (top <= -10000.0f) {
            /* A spawn can sit over a one-column collider gap.  Use the nearest
             * walkable column instead of leaving that NPC hanging in mid-air;
             * no horizontal move is made, so the PC placement is preserved. */
            float best_d = 1e9f;
            static const float dxs[] = {-1.2f, -0.8f, -0.4f, 0.4f, 0.8f, 1.2f};
            for (int k = 0; k < 6; k++) {
                float fl = raw_floor
                    ? pack_floor_top_raw(&G.stage, e->x + dxs[k] - hw,
                                         e->x + dxs[k] + hw,
                                         base + lift, lift + 1.5f)
                    : pack_floor_top(&G.stage, e->x + dxs[k] - hw,
                                     e->x + dxs[k] + hw,
                                     base + lift, lift + 1.5f);
                float d = fabsf(fl - base);
                if (fl > -10000.0f && d < best_d) { best_d = d; top = fl; }
            }
        }
        if (top > -10000.0f) {
            /* Align static enemies that landed on Stage 3's foreground
             * walkway with the player's authored line.  Enemies on a raw ledge
             * or another floor are not moved. */
            top = stage3_drop_on_player_walkway(top, e->x, hw);
            e->y = top + foot;
            e->on_ground = 1;
        }
    }
}

/* Enemy7's weakpoints are separate authored colliders, not the body. */
static float enemy7_core_bob(const Enemy *e, int idx)
{
    if (!e->core_move || idx != 0) return 0.0f;
    /* State_Enemy7_Stand: DOLocalMoveY(localY + 1.275, 2 s), yoyo,
     * InOutQuart on Enemy7_2's enemy7Core1View. */
    float ph = fmodf(G.time, 4.0f);
    float t = (ph < 2.0f) ? ph * 0.5f : (4.0f - ph) * 0.5f;
    float eased = (t < 0.5f) ? 8.0f * t * t * t * t
                             : 1.0f - 8.0f * powf(1.0f - t, 4.0f);
    return 1.275f * eased;
}

static void enemy7_core_box(const Enemy *e, int idx, float *cx, float *cy,
                            float *hw, float *hh)
{
    /* The bullet/attack collider that actually receives damage is the core's
     * Body_Hit: BoxCollider2D 0.500x0.500 at the core transform (all_colliders
     * level3, Enemy7CoreView).  The smaller 0.468 box is the inner root shape
     * and made standing shots slip below the 60 HP cores. */
    *cx = e->x + E7_CORE_DX;
    *cy = e->y + E7_CORE_DY + E7_CORE_STEP * (float)idx +
          enemy7_core_bob(e, idx);
    *hw = 0.250f;
    *hh = 0.250f;
}

static void enemy7_damage_core(Enemy *e, int i, int dmg, float sx, float sy)
{
    if (i < 0 || i >= e->core_count || !e->core_alive[i]) return;
    e->core_flash_t[i] = 0.14f;
    /* Enemy7Core is its own EnemyCollect.  BulletHitEnemyPrecenter spawns
     * DamageNumbersPro at the bullet position and adds (0,.2).  Melee passes
     * its attack centre through the same contact point. */
    damage_number_spawn(sx, sy, dmg);
    e->core_hp[i] -= dmg;
    if (e->core_hp[i] <= 0) {
        e->core_hp[i] = 0;
        e->core_alive[i] = 0;
        /* Enemy7CoreView.enemy即BreakFlg=1, breakEffectPoint=null,
         * breakEffectScale=1: release spawns EnemyBreak at the core and the
         * prefab's NSoundPlayView plays Brake.  It is not a body death. */
        enemy_break_burst(e->x + E7_CORE_DX,
                          e->y + E7_CORE_DY + E7_CORE_STEP * (float)i +
                          enemy7_core_bob(e, i));
    }
    e->hp = 0;
    for (int k = 0; k < e->core_count; k++)
        if (e->core_alive[k]) e->hp += e->core_hp[k];
    if (e->hp <= 0) {
        /* State_Enemy7_Break: five bursts, ten frames apart, then the
         * prefab is released. */
        e->ai_state = 5;
        e->ai_t = 0.0f;
        e->phase = 0;
    }
}

static int enemy7_hit_cores(Enemy *e, float cx, float cy, float hw, float hh,
                            int dmg)
{
    int hit = 0;
    if (e->id != 7 || e->dead || e->ai_state == 5) return 0;
    for (int i = 0; i < e->core_count; i++) {
        if (!e->core_alive[i]) continue;
        float kx, ky, khw, khh;
        enemy7_core_box(e, i, &kx, &ky, &khw, &khh);
        if (!overlaps(cx, cy, hw, hh, kx, ky, khw, khh)) continue;
        hit = 1;
        enemy7_damage_core(e, i, dmg, cx, cy);
    }
    return hit;
}

/* Enemy7 is a weakpoint prefab whose body is handled by its cores.  The
 * worm nest (id5, 40 HP) and tentacle bed (id8, 99999 HP) both carry an
 * authored Body_Hit collider and must use their extracted boxes. */
static int enemy_has_body(int id)
{
    return id != 7;
}

/* Floor fixtures with no locomotion and no hit rigidbody.  The gas rock /
 * worm nest is the authored stationary enemy; only its spawned worms move. */
static int enemy_is_immovable(int id)
{
    return id == 5;
}

enum { HIT_KNOCK_NONE = 0, HIT_KNOCK_MELEE = 1, HIT_KNOCK_AIR = 2 };

static void player_hit_enemy(Enemy *e, int dmg, int knock, float sx, float sy)
{
    if (!e || e->dead || !e->active) return;
    if (!enemy_targetable(e)) return;
    if (e->boss)
        npc_diag("boss hit id=%d hp=%d dmg=%d state=%d n=%d active=%d dead=%d",
                 e->id, e->hp, dmg, G.boss_state, G.nenemies, e->active, e->dead);
    if (!enemy_has_body(e->id)) {
        /* Enemy7's invulnerable body produces no damage number and no hit
         * flash on PC; both bullet and melee paths handle its cores. */
        return;
    }
    /* BulletHitEnemyPrecenter ignores invulnerable 99999-HP objects. */
            if (e->hp >= 99999) {
            /* The floor tentacle bed is an unkillable authored hazard.  The
             * player can be hurt by it but cannot destroy it, so it must not
             * flash as though a hit landed. */
            if (e->id != 8) e->hit_flash_t = 0.14f;
            return;
        }
    /* Stage3_UdongePopPoint disables bodyHitCollider for one second. */
    if (e->id == 13 && e->spawn_cd > 0) return;
    damage_number_spawn(sx, sy, dmg);
    e->hp -= dmg;
    if (e->boss)
        npc_diag("boss after dmg id=%d hp=%d state=%d n=%d",
                 e->id, e->hp, G.boss_state, G.nenemies);
    /* State_Spider_fall.OnDamage calls CngSpiderFall: a hanging spider drops
     * when it is hit, even if the hit does not kill it. */
    if (e->id == 11 && e->variant == 1 && e->phase == 0) {
        e->phase = 1;
        e->ai_state = 2;
        e->on_ground = 0;
    }
    /* Visual hit reaction requested for this port: every enemy flashes red
     * (an additive red halo plus a red body tint) for 0.14 s. */
    e->hit_flash_t = 0.14f;
    /* EnemyStateBase.MoveCharaX decrements this and skips locomotion. */
    e->move_off = 30;
    if (enemy_is_immovable(e->id)) {
        /* Damage only; the gas rock's rigidbody is never pushed. */
        e->knock_vx = e->knock_vy = 0.0f;
        e->knock_t = 0;
    } else if (knock == HIT_KNOCK_MELEE) {
        /* State_Pl_Attack.OnHitAction: rb.velocity = (5,30)/mass. */
        e->knock_vx = 5.0f / 5.0f;
        e->knock_vy = 30.0f / 5.0f;
        e->knock_t = 30;
        e->on_ground = 0;
    } else if (knock == HIT_KNOCK_AIR) {
        /* State_Pl_JumpAtk.OnHitAction: rb.velocity = (30,10)/mass. */
        e->knock_vx = 30.0f / 5.0f;
        e->knock_vy = 10.0f / 5.0f;
        e->knock_t = 30;
        e->on_ground = 0;
    }
    G.shake = 0.10f;
    if (e->hp <= 0) {
        /* The killing blow itself is not a hit reaction: the authored death
         * effect replaces the red capture/hit flash from this frame on. */
        e->hit_flash_t = 0.0f;
        if (e->id == 14) {
            /* Stage3Boss.LateUpdate only sets FuckingEnemyId=16 when the
             * PLAYER's HP reaches zero.  The boss's own HP-zero branch starts
             * BossEndEffect / State_Boss3_Death, releases everything except
             * the boss, and opens the arena after the authored 1.5 s delay. */
            G.boss_alive = 0;
            G.boss_state = 3;
            G.boss_dead_t = 0.0f;
            G.boss_enemy = (int)(e - G.enemies);
            /* Stage3Boss has no camera shake on death. */
            G.shake = 0.0f;
            e->anim_t = 0.0f;
            e->ai_t = 0.0f;
            G.nbullets = 0;
            for (int j = 0; j < G.nenemies; j++) {
                if (j == G.boss_enemy || !G.enemies[j].active) continue;
                effect_burst(G.enemies[j].x, G.enemies[j].y, EFFECT_BREAK);
                G.enemies[j].dead = 1;
                G.enemies[j].active = 0;
            }
            /* BossEndEffect stops BossBtl with FadeOutTime 0.5. */
            audio_fade_bgm(0.5f);
            return;
        }
        if (e->boss) {
            /* Stage1Boss keeps loop_end visible for the first 2.7 s.  The
             * prefab is only released immediately before the big explosion. */
            G.boss_alive = 0;
            G.boss_state = 3;
            G.boss_dead_t = 0.0f;
            G.boss_enemy = (int)(e - G.enemies);
            npc_diag("boss death id=%d slot=%d n=%d loaded=%d",
                     e->id, G.boss_enemy, G.nenemies, G.loaded);
            /* Stage1Boss shakes boss1View, not ProCamera2D (DOShakePosition
             * starts at 0.7 s and is drawn on the corpse). */
            G.shake = 0.0f;
            /* PlayAnime("loop_end") restarts clip 0 from time zero.  The
             * controller does have a loop_end state (index 7, clip 0, loop);
             * its state machine then runs State_Boss1_End with no transitions. */
            e->anim_t = 0.0f;
            e->ai_t = 0.0f;
            /* Stage2Boss.BossEndEffect puts bPostion at the BossCollect view
             * root +0.8.  The killed boss's packed sprite centre is above
             * that root, so subtract the prefab pivot offset below. */
            if (G.stage_index == 3) {
                boss1_prelight_explosion(e->x, e->y);   /* 死ぬ前光 #1 */
            } else {
                /* Stage2Boss uses BossCollect.View.transform.position + 0.8.
                 * e->y is the packed sprite centre; the Boss2 prefab root is
                 * 0.38 * height below it (pivot 0.12). */
                G.boss_fx_x = e->x;
                G.boss_fx_y = boss2_effect_y(e);
                boss1_prelight_explosion(G.boss_fx_x, G.boss_fx_y);
            }
            enemy_se("Brake");   /* 死ぬ前光 NSoundPlayView */
            /* Stage2Boss.LateUpdate plays Dragon_Attack_1 as soon as HP hits
             * zero; BossEndEffect plays it again at the 2.7 s explosion. */
            if (G.stage_index == 4) audio_play_se("Dragon_Attack_1");
            /* Stage1Boss.LateUpdate stops BossBtl with FadeOutTime 0.5 and
             * releases every non-boss enemy and bullet. */
            audio_fade_bgm(0.5f);
            G.nbullets = 0;
            /* Stage1Boss.BossEndEffect: input stays locked for the 0.7 s
             * pre-light, 2 s explosion and 1.7 s aftermath (4.4 s total); the
             * arena wall comes down only at the end. */
            for (int j = 0; j < G.nenemies; j++) {
                if (G.enemies[j].id == 41) G.enemies[j].dead = 1;
            }
        } else if (e->id == 15) {
            /* State_SpiderWeb_Death: cobweb_break, collider off, localScale.y
             * 1 -> 0 over 0.3 s, then the view is released.  There is no
             * enemyBreak fire or Bomm for a web. */
            e->dead = 1;
            e->death_t = 0.30f;
            enemy_se("cobweb_break");
        } else {
            e->dead = 1;
            /* Keep the sprite for the authored break window instead of
             * popping out on the killing frame.  Every Stage 1 species uses
             * the enemyBreak fire; e1/tentacle_botu is the *capture* clip
             * (it draws Udonge in the tentacle bed), never a death drawing. */
            e->death_t = 0.30f;
            effect_burst(e->x, e->y, EFFECT_BREAK);   /* effectPrefab.enemyBreak */
            effect_burst(e->x, e->y + 0.18f, EFFECT_BREAK);
            enemy_se("Bomm");
        }
    }
}

static void attack_reset_overlaps(void)
{
    for (int i = 0; i < G.nenemies; i++) {
        G.enemies[i].atk_was[0] = 0;
        G.enemies[i].atk_was[1] = 0;
        G.enemies[i].atk_was[2] = 0;
    }
    for (int i = 0; i < G.nprops; i++) G.props[i].atk_was = 0;
}

static int red_ball_live(const Bullet *b)
{
    return !b->friendly && b->kind == 3 && !b->landed && b->life > 0.0f;
}

static void red_ball_pop(Bullet *b)
{
    effect_burst(b->x, b->y, EFFECT_MINIFIRE);
    enemy_se("red_bullet_impact");
    b->life = 0.0f;
}

/* RedSlimeBullet is a capture projectile, so the normal contact path would
 * only consume it on the player.  Udonge can shoot or slash it out of the air
 * like any other hostile shot; red_ball_pop plays the authored impact sound
 * and mini-fire effect. */
static void deflect_red_balls_circle(float cx, float cy, float r)
{
    for (int i = 0; i < G.nbullets; i++) {
        Bullet *b = &G.bullets[i];
        if (!red_ball_live(b)) continue;
        if (!overlaps_circle(b->x, b->y, 0.26f, cx, cy, r, r)) continue;
        red_ball_pop(b);
    }
}

/* A UdongeAttack collider is a real trigger: OnTriggerEnter2D fires when it
 * first overlaps an enemy and again only after it exits and re-enters.  Keep
 * that enter state per enemy and per Enemy7 core while the collider moves. */
static void player_attack_hit(float cx, float cy, float r, int dmg, int knock)
{
    deflect_red_balls_circle(cx, cy, r);
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->dead || !e->active || !enemy_body_enabled(e)) continue;
        if (!enemy_targetable(e)) continue;
        if (e->id == 7) {
            if (e->ai_state == 5) continue;
            for (int k = 0; k < e->core_count; k++) {
                if (!e->core_alive[k]) continue;
                float kx, ky, khw, khh;
                enemy7_core_box(e, k, &kx, &ky, &khw, &khh);
                int ov = overlaps_circle(cx, cy, r, kx, ky, khw, khh);
                if (ov && !e->atk_was[1 + k]) {
                    e->atk_was[1 + k] = 1;
                    enemy7_damage_core(e, k, dmg, cx, cy);
                } else if (!ov) {
                    e->atk_was[1 + k] = 0;
                }
            }
            continue;
        }
        int ov = enemy_body_hits_circle(e, cx, cy, r);
        if (ov && !e->atk_was[0]) {
            e->atk_was[0] = 1;
            player_hit_enemy(e, dmg, knock, cx, cy);
        } else if (!ov) {
            e->atk_was[0] = 0;
        }
    }
    if (dmg <= g_melee_dmg) {
        for (int i = 0; i < G.nprops; i++) {
            Prop *p = &G.props[i];
            if (!p->active || p->type != 4) continue;
            float hw = p->w > 0.01f ? p->w * 0.5f : 0.1317711f;
            float hh = p->h > 0.01f ? p->h * 0.5f : 1.29f;
            if (overlaps_circle(cx, cy, r, p->x, p->y, hw, hh) &&
                !p->atk_was) {
                p->atk_was = 1;
                stage_wall_hit(p, cx, cy);
            }
        }
    }
}

static void enemy_melee_player(float cx, float cy, float hw, float hh,
                               int dmg, float from_x, int gameover_id,
                               int enemy_index)
{
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    if (!G.h_active && overlaps(cx, cy, hw, hh, pcx, pcy, phw, phh)) {
        /* player_damage applies the normal invulnerability gate and also
         * handles a second hit while the player is down. */
        player_damage(dmg, from_x, gameover_id, enemy_index, 1);
    }
}

static void shot_udonge_bullet(void)
{
    float a = (G.facing > 0) ? 0.0f : 180.0f;
    a += ((float)(rand() % 2001) / 100.0f) - 10.0f;
    float r = a * (float)M_PI / 180.0f;
    /* PC PlayerLinerShotSet: player.transform.position + (0.5*facing, 0.6)
     * then UdongeBullet AddForce(200) with mass 1 at a 0.02 fixed step, i.e.
     * 4.0 world units/s.  G.py is the collider centre, PL_HH above the PC
     * transform pivot, so the 0.6 offset must be measured from the feet. */
    spawn_bullet_ex(G.px + G.facing * 0.5f, G.py - PL_HH + 0.6f,
                    cosf(r) * 4.0f, sinf(r) * 4.0f, 1, g_bullet_dmg, 0, 0.0f, -1);
#ifdef UDONGE_PREVIEW
    dbg_log("shot spawn px=%.3f py=%.3f vx=%.3f vy=%.3f",
            G.px + G.facing * 0.5f, G.py - PL_HH + 0.6f,
            cosf(r) * 4.0f, sinf(r) * 4.0f);
#endif
    enemy_se("N_Shot");
}

#define MAX_SELECT_SHOTS 32
typedef struct {
    float x, y, vx, vy, age, life;
    int slowed;
} SelectShot;
static SelectShot g_select_shots[MAX_SELECT_SHOTS];
static int g_nselect_shots = 0;

static void select_reset_shots(void)
{
    g_nselect_shots = 0;
}

static int select_action_active(void)
{
    return G.select_pstate >= PS_SHOT_STAND && G.select_pstate <= PS_JUMP_ATK;
}

static void select_start_shot(int state)
{
    G.select_pstate = state;
    G.select_pstate_t = 0.0f;
    G.select_shot_i = 0;
    G.select_muzzle_done = 0;
    G.select_muzzle_t = 0.0f;
}

static void select_start_melee(int state)
{
    G.select_pstate = state;
    G.select_pstate_t = 0.0f;
    /* Do not start the timer here: the first update frame assigns the hand
     * anchor.  Starting it now drew one frame at the previous attack's (or
     * the origin's) coordinates before select_update_action moved it. */
    G.select_muzzle_t = 0.0f;
    enemy_se("AtackSE");
}

static void select_spawn_shot(void)
{
    if (g_nselect_shots >= MAX_SELECT_SHOTS) return;
    float a = (G.select_move_dir > 0) ? 0.0f : (float)M_PI;
    a += (((float)(rand() % 2001) / 100.0f) - 10.0f) * (float)M_PI / 180.0f;
    SelectShot *s = &g_select_shots[g_nselect_shots++];
    /* StageSelectBase uses the same GameSceneBase PlayerLinerShotSet and
     * UdongeBullet at 100 px/unit: (0.5, 0.6) world -> (50, 60) px,
     * AddForce(200) -> 4.0 u/s -> 400 px/s, slow at 0.3 s.  The PC's slowed
     * path reaches 2.28 units; 8.7 s (522 frames) gives the requested
     * doubled 4.56 units. */
    s->x = G.select_px + G.select_move_dir * 50.0f;
    s->y = G.select_py - 60.0f;
    s->vx = cosf(a) * 400.0f;
    s->vy = sinf(a) * 400.0f;
    s->age = 0.0f;
    /* Same slowed travel as the in-stage UdongeBullet: the PC reaches
     * 2.28 units, so 8.7 s gives the requested 4.56 units (twice). */
    s->life = 8.7f;
    s->slowed = 0;
#ifdef UDONGE_PREVIEW
    dbg_log("select shot spawn x=%.2f y=%.2f vx=%.2f vy=%.2f", s->x, s->y,
            s->vx, s->vy);
#endif
    enemy_se("N_Shot");
}

static void select_update_action(const Input *in, float dt)
{
    if (!select_action_active()) {
        if (in->fire && !G.select_prev_fire) {
            if (!G.select_on_ground) select_start_shot(PS_SHOT_AIR);
            else if (G.select_walking) select_start_shot(PS_SHOT_RUN);
            else select_start_shot(PS_SHOT_STAND);
        } else if (in->attack_pressed) {
            select_start_melee(!G.select_on_ground ? PS_JUMP_ATK : PS_ATK1);
        }
        G.select_prev_fire = in->fire;
        return;
    }

    G.select_pstate_t += dt;
    float t = G.select_pstate_t;
    if (G.select_muzzle_t > 0.0f) {
        G.select_muzzle_t -= dt;
        if (G.select_muzzle_t < 0.0f) G.select_muzzle_t = 0.0f;
    }
    if (G.select_pstate == PS_SHOT_STAND || G.select_pstate == PS_SHOT_RUN ||
        G.select_pstate == PS_SHOT_AIR) {
        float times[3] = {0.233f, 0.367f, 0.500f};
        int nshots = 3;
        if (G.select_pstate == PS_SHOT_RUN) {
            times[1] = 0.417f;
            nshots = 2;
        } else if (G.select_pstate == PS_SHOT_AIR) {
            times[0] = 0.133f; times[1] = 0.267f; times[2] = 0.400f;
        }
        while (G.select_shot_i < nshots && t >= times[G.select_shot_i]) {
            select_spawn_shot();
            G.select_shot_i++;
        }
        /* State_Pl_AttackShot creates its UdongeAttack at 0.2 s, with the
         * authored muzzle at feet +(0.419, 0.565).  The hub previously played
         * only the sound; draw the same 15-sample swing here. */
        if (!G.select_muzzle_done && t >= 0.2f) {
            G.select_muzzle_x = G.select_px + G.select_move_dir * 0.419f * PPU;
            G.select_muzzle_y = G.select_py - 0.565f * PPU;
            G.select_muzzle_flip = G.select_move_dir < 0;
            G.select_muzzle_t = 0.233333f;
            enemy_se("N_Shot_S");
            G.select_muzzle_done = 1;
        }
        float end = (G.select_pstate == PS_SHOT_RUN) ? 0.560f : 0.733f;
        if (t >= end) G.select_pstate = PS_STAND;
    } else if (G.select_pstate == PS_ATK1 || G.select_pstate == PS_ATK2) {
        /* Same authored anchors as State_Pl_Attack: Attack_1 is feet
         * +(0.638, 0.396), Attack_2 is feet +(0.683, 1.027). */
        float ax = (G.select_pstate == PS_ATK1) ? 0.638f : 0.683f;
        float ay = (G.select_pstate == PS_ATK1) ? 0.396f : 1.027f;
        G.select_muzzle_x = G.select_px + G.select_move_dir * ax * PPU;
        G.select_muzzle_y = G.select_py - ay * PPU;
        G.select_muzzle_flip = G.select_move_dir < 0;
        G.select_muzzle_t = 0.233333f - t;
        if (in->attack_pressed && t > 0.06f) {
            select_start_melee(G.select_pstate == PS_ATK1 ? PS_ATK2 : PS_ATK1);
        } else {
            float end = (G.select_pstate == PS_ATK1) ? 0.533f : 0.583f;
            if (t >= end) G.select_pstate = PS_STAND;
        }
    } else if (G.select_pstate == PS_JUMP_ATK) {
        /* State_Pl_JumpAtk lerps its collider from AirAtkStart to AirAtkEnd
         * over 0.25 s; the swing follows the same point. */
        float u = t / 0.25f;
        if (u < 0.0f) u = 0.0f;
        if (u > 1.0f) u = 1.0f;
        float ax = 0.320f + (0.850f - 0.320f) * u;
        float ay = 1.289f + (0.270f - 1.289f) * u;
        G.select_muzzle_x = G.select_px + G.select_move_dir * ax * PPU;
        G.select_muzzle_y = G.select_py - ay * PPU;
        G.select_muzzle_flip = G.select_move_dir < 0;
        G.select_muzzle_t = 0.233333f - t;
        if (t >= 0.583f) G.select_pstate = PS_STAND;
    }
    G.select_prev_fire = in->fire;
}

static void select_update_shots(float dt)
{
    for (int i = 0; i < g_nselect_shots; i++) {
        SelectShot *s = &g_select_shots[i];
        s->x += s->vx * dt;
        s->y += s->vy * dt;
        s->age += dt;
        s->life -= dt;
        if (!s->slowed && s->age >= 0.3f) {
            s->vx *= 0.1f;
            s->vy *= 0.1f;
            s->slowed = 1;
#ifdef UDONGE_PREVIEW
            dbg_log("select shot slow x=%.2f y=%.2f age=%.3f", s->x, s->y, s->age);
#endif
        }
        if (s->life <= 0.0f || s->x < -20.0f || s->x > VIEW_W + 20.0f ||
            s->y < -20.0f || s->y > VIEW_H + 20.0f) {
            g_select_shots[i] = g_select_shots[--g_nselect_shots];
            i--;
        }
    }
}

static void shot_muzzle_hit(void)
{
    /* UdongeAttack at shotAttackPostion, scaled 0.5: a 0.5-radius circle
     * becomes 0.25.  The authored child is feet +(0.419,0.565). */
    float cx = G.px + G.facing * 0.419f;
    float cy = G.py - PL_HH + 0.565f;
    player_attack_hit(cx, cy, 0.25f, g_melee_dmg, HIT_KNOCK_NONE);
}

static void enter_shot(int state)
{
    G.pstate = state;
    G.pstate_t = 0.0f;
    G.pshot_i = 0;
    G.p_muzzle_done = 0;
    G.p_hit_done = 0;
    attack_reset_overlaps();
    if (state == PS_SHOT_AIR) {
        G.pvx *= 0.2f;
        G.pvy *= 0.2f;
    } else if (state == PS_SHOT_RUN) {
        /* run shot keeps its movement, as OnNavigate runs PlayerMovePre */
    } else {
        G.pvx = 0.0f;
    }
}

static void enter_melee(int state)
{
    G.pstate = state;
    G.pstate_t = 0.0f;
    G.p_hit_done = 0;
    attack_reset_overlaps();
    G.pvx = 0.0f;
    enemy_se("AtackSE");
}

static void player_suberu_move(const Input *in, float speed, float dt);

static void update_attack(const Input *in, float dt)
{
    G.pstate_t += dt;
    float t = G.pstate_t;

    if (G.pstate == PS_SHOT_STAND || G.pstate == PS_SHOT_RUN ||
        G.pstate == PS_SHOT_AIR) {
        float times[3];
        int nshots = 3;
        if (G.pstate == PS_SHOT_STAND) {
            times[0] = 0.233f; times[1] = 0.367f; times[2] = 0.500f;
        } else if (G.pstate == PS_SHOT_RUN) {
            times[0] = 0.233f; times[1] = 0.417f; nshots = 2;
        } else {
            times[0] = 0.133f; times[1] = 0.267f; times[2] = 0.400f;
        }
        while (G.pshot_i < nshots && t >= times[G.pshot_i]) {
            shot_udonge_bullet();
            G.pshot_i++;
        }
        /* PC State_Pl_AttackShot creates its scaled UdongeAttack at 0.2 s;
         * its magic bullets follow the authored animation events above.  The
         * trigger then stays active until the animation releases it. */
        if (t >= 0.2f) {
            if (!G.p_muzzle_done) {
                /* State_Pl_AttackShot creates one UdongeAttack at
                 * shotAttackPostion 0.2 s into the state.  It must not be
                 * recreated for each animation-event bullet. */
                G.muzzle_x = G.px + G.facing * 0.419f;
                G.muzzle_y = G.py - PL_HH + 0.565f;
                G.muzzle_flip = G.facing < 0;
                G.muzzle_t = 0.233333f;
                enemy_se("N_Shot_S");
                G.p_muzzle_done = 1;
            }
            shot_muzzle_hit();
        }
        /* The air shot is a short hover: velocity is killed and gravity is 0.2. */
        if (G.pstate == PS_SHOT_AIR) {
            /* PC keeps the 20% air velocity; Rigidbody2D drag is zero. */
            G.pvy -= GRAVITY * 0.2f * dt;
            if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
        } else {
            G.pvy -= GRAVITY * dt;
            if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
        }
        if (G.pstate == PS_SHOT_RUN) {
            float sp = (G.jumps >= 2 && !G.on_ground) ? RUN_SPEED * 0.75f : RUN_SPEED;
            if (G.web_t > 0) sp *= 0.25f;
            if (G.suberu_t > 0) {
                /* State_Pl_RunAttackShot preserves velocity while SuberuFlame
                 * is active and adds PlayerMovePre force toward the stick. */
                player_suberu_move(in, sp, dt);
                if (in->mx != 0) G.facing = in->mx > 0 ? 1 : -1;
            } else {
                G.pvx = in->mx * sp;
                if (fabsf(G.pvx) > 0.05f) G.facing = G.pvx > 0 ? 1 : -1;
            }
        }
        if (G.on_ground && G.suberu_t <= 0) G.pvx *= 0.70f;
        float end = (G.pstate == PS_SHOT_STAND) ? 0.733f :
                    (G.pstate == PS_SHOT_RUN) ? 0.560f : 0.700f;
        if (t >= end) {
            G.pstate = (G.pstate == PS_SHOT_AIR) ? PS_JUMP : PS_STAND;
            G.pstate_t = 0;
        }
        return;
    }

    if (G.pstate == PS_ATK1 || G.pstate == PS_ATK2) {
        /* State_Pl_Attack uses a 0.5-radius UdongeAttack.  Its authored
         * anchors are feet +(0.638,0.396) for Attack_1 and
         * feet +(0.683,1.027) for Attack_2.  The hitbox lives from state
         * entry to the animation end (0.4667 / 0.5000 s). */
        float end = (G.pstate == PS_ATK1) ? 0.4667f : 0.5000f;
        float ax = (G.pstate == PS_ATK1) ? 0.638f : 0.683f;
        float ay = (G.pstate == PS_ATK1) ? 0.396f : 1.027f;
        if (t <= end) {
            /* State_Pl_Attack does not scale the pooled UdongeAttack, so the
             * authored 0.5-radius circle stays at 0.5.  The same pooled
             * UdongeAttack prefab is the visible Attackeffect_0 swing. */
            float acx = G.px + G.facing * ax;
            float acy = G.py - PL_HH + ay;
            G.muzzle_x = acx;
            G.muzzle_y = acy;
            G.muzzle_flip = G.facing < 0;
            /* One shared UdongeAttack plays its 15-sample swing from state
             * entry; do not restart the clip every update. */
            G.muzzle_t = 0.233333f - t;
            player_attack_hit(acx, acy, 0.50f, g_melee_dmg,
                              HIT_KNOCK_MELEE);
        }
        if (in->attack_pressed) {
            if (G.pstate == PS_ATK1) enter_melee(PS_ATK2);
            else enter_melee(PS_ATK1);
            return;
        }
        if (t >= end) {
            G.pstate = PS_STAND;
            G.pstate_t = 0;
        }
        G.pvy -= GRAVITY * dt;
        return;
    }

    if (G.pstate == PS_JUMP_ATK) {
        /* State_Pl_JumpAtk lerps its collider from AirAtkStart to AirAtkEnd
         * over 0.25 s, then leaves it at the end point until the state exits.
         * AtkPostion is +0.649 from the feet. */
        float u = t / 0.25f;
        if (u < 0.0f) u = 0.0f;
        if (u > 1.0f) u = 1.0f;
        float ax = 0.320f + (0.850f - 0.320f) * u;
        float ay = 1.289f + (0.270f - 1.289f) * u;
        float acx = G.px + G.facing * ax;
        float acy = G.py - PL_HH + ay;
        G.muzzle_x = acx;
        G.muzzle_y = acy;
        G.muzzle_flip = G.facing < 0;
        G.muzzle_t = 0.233333f - t;
        player_attack_hit(acx, acy, 0.50f, g_melee_dmg,
                          HIT_KNOCK_AIR);
        /* PlayerMovePre's default speed is 1.0, not the 0.75 double-jump
         * penalty. */
        float sp = RUN_SPEED;
        G.pvx = in->mx * sp;
        if (fabsf(G.pvx) > 0.05f) G.facing = G.pvx > 0 ? 1 : -1;
        G.pvy -= GRAVITY * dt;
        if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
        if (G.on_ground) {
            /* State_Pl_JumpAtk.OnGroundHitEnter immediately stands. */
            G.pstate = PS_STAND;
            G.pstate_t = 0;
        }
        return;
    }
}

/* Player_Suberi has friction 0.01; the stage's Ground_Hit polygons have
 * no PhysicsMaterial2D, so Box2D combines them with the 0.4 default using
 * sqrt -> 0.0632.  With the player's gravityScale 3 this is 1.86 u/s^2 of
 * deceleration, which is the PC slide after the 420-frame SuberuFlame hit. */
#define SUBERU_FRICTION_ACCEL 1.86f

/* Ground height a little to one side of the player, for the authored slope.
 * player_floor_top keeps the foreground walkway (the liquid banks are part of
 * it); the raw floor is the fallback for a plain tile slope. */
static float player_slope_probe(float x, float feet)
{
    float top = player_floor_top(x - PL_FOOT_HW, x + PL_FOOT_HW,
                                 feet, 0.60f, 0.60f);
    if (top <= -10000.0f)
        top = pack_floor_top_raw(&G.stage, x - PL_FOOT_HW, x + PL_FOOT_HW,
                                 feet + 0.60f, 1.20f);
    return top;
}

static float player_ground_slope_rad(void)
{
    const float probe = 0.30f;
    float feet = G.py - PL_HH;
    float l = player_slope_probe(G.px - probe, feet);
    float r = player_slope_probe(G.px + probe, feet);
    if (l <= -10000.0f || r <= -10000.0f) return 0.0f;
    float s = atan2f(r - l, probe * 2.0f);
    if (s > 1.0f) s = 1.0f;
    if (s < -1.0f) s = -1.0f;
    return s;
}

/* How far below the feet a continuous slope may place the next surface in
 * one physics frame.  Flat ground keeps the caller's ledge boundary; a real
 * slope follows about twice the horizontal step, capped so a tall ledge is
 * still a fall. */
static float player_slope_follow_drop_step(float step, float flat_drop)
{
    /* Limit the larger follow distance to Stage 3, the only stage whose
     * slopes the owner asked to change.  Cap at 0.25 so a real ledge still
     * starts a fall instead of snapping the body down. */
    if (G.stage_index != 2) return flat_drop;
    if (fabsf(player_ground_slope_rad()) <= 0.05f) return flat_drop;
    float d = fabsf(step) * 2.0f + 0.06f;
    if (d < flat_drop) d = flat_drop;
    if (d > 0.25f) d = 0.25f;
    return d;
}

static float player_slope_follow_drop(float dt, float flat_drop)
{
    return player_slope_follow_drop_step(G.pvx * dt, flat_drop);
}

/* The three liquid patches in the reference pictures, plus the egg-pool
 * liquid.  The patches are the white liquid drawn on the Stage 2 texture
 * (stageG): x62.78..65.66, x66.97..70.33 and x79.33..82.47.  The WhiteMon 3
 * body at x70.426 sits on dry slope, so the second patch stops at x70.33.
 * The slope above the egg pool (x51..58) is not included.
 *
 * The x range alone also caught the dry upper routes and lower ledges that
 * share the same x.  The stage pack puts the liquid slope at
 * y-2.27..-3.88 in patch 1, y-5.80..-6.92 in patch 2 and y-5.25..-5.39 in
 * patch 3.  The dry routes at the same x are the x66.97 ledges at y2.63/4.18,
 * the x70 one-way at y-4.205, the x65.0..65.5 lower one-way at y-3.883 and
 * the x65.66 cliff bottom at y-5.20.  The ceiling rejects the routes above
 * the liquid; the highest-surface query rejects the ledges below it. */
static int stage2_liquid_patch(float x, float feet)
{
    float ceiling;
    if (x >= 62.78f && x <= 65.66f) ceiling = -2.00f;
    else if (x >= 66.97f && x <= 70.33f) ceiling = -4.80f;
    else if (x >= 79.33f && x <= 82.47f) ceiling = -4.80f;
    else return 0;
    if (feet > ceiling) return 0;
    /* The liquid is the highest surface under the player's head.  A lower
     * ledge or cliff bottom at the same x is not the liquid. */
    float top = pack_floor_top_raw(&G.stage, x - PL_FOOT_HW,
                                   x + PL_FOOT_HW, feet + 2.0f, 2.35f);
    if (top <= -10000.0f) return 0;
    return fabsf(feet - top) <= 0.35f;
}

static int stage2_liquid_trigger(void)
{
    if (G.stage_index != 1) return 0;
    if (stage2_field_overlap()) return 1;   /* egg-pool liquid only */
    if (G.py - PL_HH <= -11.6f) return 0;
    return stage2_liquid_patch(G.px, G.py - PL_HH);
}

static void player_suberu_friction(float dt)
{
    if (!G.on_ground) return;
    /* PC keeps the Player_Suberi material on the body while SuberuFlame runs.
     * Box2D's normal impulse cancels the perpendicular gravity and the
     * tangential part (g*sin(theta), projected to x by cos(theta)) slides her
     * down every bank, not only the Stage 2 liquid.  Flat ground keeps the
     * 1.86 u/s^2 deceleration. */
    float c = 1.0f;
    float ang = player_ground_slope_rad();
    if (fabsf(ang) > 0.03f) {
        c = cosf(ang);
        G.pvx -= GRAVITY * sinf(ang) * c * dt;
    }
    float fr = SUBERU_FRICTION_ACCEL * c * c * dt;
    if (fabsf(G.pvx) <= fr) G.pvx = 0.0f;
    else G.pvx -= (G.pvx > 0.0f ? fr : -fr);
    if (G.pvx > MAX_FALL) G.pvx = MAX_FALL;
    if (G.pvx < -MAX_FALL) G.pvx = -MAX_FALL;
}

static void player_suberu_move(const Input *in, float speed, float dt)
{
    /* PlayerMovePre leaves rigidbody.velocity.x alone while SuberuFlame > 0
     * and adds force 2*num3 only below the target speed.  The player's mass
     * is 1, so AddForce's velocity step is 2*speed*dt. */
    if (in->mx != 0 && fabsf(G.pvx) < speed)
        G.pvx += (float)in->mx * speed * 2.0f * dt;
}

/* CharacterView.PlaySe("Fot_Step") replaces the footstep with one of
 * Kutyu_1..8/0 while SuberuFlame is active. */
static void player_step_se(void)
{
    if (G.suberu_t <= 0) {
        enemy_se("Fot_Step");
        return;
    }
    int n = rand() % 9;
    char se[16];
    snprintf(se, sizeof(se), "Kutyu_%d", (n + 1) % 9);
    enemy_se(se);
}

static void update_normal(const Input *in, float dt)
{
    int was_crouch = G.prev_crouch;
    if (G.drop_t > 0.0f) G.drop_t -= dt;
    if (G.crouch_up_t > 0.0f) G.crouch_up_t -= dt;

    /* State_PL_Stand enters Crouch only on Down while stationary; a
     * left/right press exits Crouch to Move.  There is no crouch-walk. */
    if (G.crouch && (!in->down || in->mx != 0)) G.crouch = 0;
    if (!G.crouch && G.on_ground && in->down && in->mx == 0) {
        G.crouch = 1;
        G.crouch_frames = 0;
    }
    if (G.crouch) {
        if (in->down) G.crouch_frames++;
        /* CrouchFlame > 10 while on GroundLayer 9: ignore that one-way
         * collider for 0.5 s and fall through. */
        if (G.on_ground && in->down && G.crouch_frames > 10 &&
            G.drop_t <= 0.0f && player_on_oneway()) {
            G.drop_t = 0.5f;
            G.on_ground = 0;
            G.pvy = -0.5f;
            G.crouch = 0;
        }
    }
    if (was_crouch && !G.crouch && G.on_ground) G.crouch_up_t = 0.33f;
    G.prev_crouch = G.crouch;
    if (G.land_t > 0.0f) G.land_t -= dt;

    float speed = RUN_SPEED;
    if (G.web_t > 0) speed *= 0.25f;
    if (!G.on_ground && G.jumps >= 2) speed *= 0.75f;
    int suberu = G.suberu_t > 0;
    if (suberu) {
        /* SuberuFlame does not overwrite velocity: it keeps the current
         * horizontal motion and accelerates slowly toward the stick. */
        player_suberu_move(in, speed, dt);
    } else {
        G.pvx = G.crouch ? 0.0f : in->mx * speed;
    }
    if (!G.crouch && in->mx != 0) {
        G.facing = in->mx > 0 ? 1 : -1;
        G.walk_time += dt;
    } else if (!suberu && fabsf(G.pvx) > 0.05f) {
        G.facing = G.pvx > 0 ? 1 : -1;
        G.walk_time += dt;
    }

    if (!G.on_ground) G.pstate = PS_JUMP;
    else if (G.crouch) G.pstate = PS_CROUCH;
    else if (suberu ? in->mx != 0 : fabsf(G.pvx) > 0.05f) G.pstate = PS_RUN;
    else G.pstate = PS_STAND;
    if (!G.prev_on_ground && G.on_ground) G.land_t = 0.17f;
    G.prev_on_ground = G.on_ground;

    if (in->jump_pressed) {
        int ground_jump = G.on_ground;
        {
            float tf = G.py - PL_HH;
            float tfp = player_support_top_at_foot(G.px, tf, 0.20f, 0.18f);
            float tbp = player_body_floor_top(tf, JUMP_VEL * JUMP_VEL /
                                              (2.0f * GRAVITY), 0.12f);
            dbg_log("JUMP t=%.3f px=%.3f py=%.3f feet=%.3f on=%d foot=%.3f body=%.3f pvy=%.2f pst=%d jf=%d skip=%d",
                    (double)G.time, (double)G.px, (double)G.py, (double)tf,
                    G.on_ground, (double)tfp, (double)tbp, (double)G.pvy,
                    G.pstate, G.jump_frames, G.jump_floor_skip);
        }
        /* PC State_PL_Stand and State_Pl_Move OnJumpBtn have no slope or
         * facing test: they set velocity.y = 6 whenever she is in a grounded
         * state.  Her ground contact is the 0.010-wide GroundCol under the
         * centre, not the body box.  Accept that support first, so a slope
         * can never turn the press into an air jump just because the port's
         * frame order cleared on_ground first.  The Stage 2 Suberu/slippery
         * slopes keep their own handling and are not touched here. */
        if (G.suberu_t <= 0) {
            float feet = G.py - PL_HH;
            float foot = player_support_top_at_foot(G.px, feet, 0.20f, 0.18f);
            if (foot > -10000.0f) {
                G.py = foot + PL_HH;
                feet = foot;
                ground_jump = 1;
            }
        }
        if (ground_jump) {
            G.pvy = JUMP_VEL;
            G.on_ground = 0;
            G.jumps = 1;
            G.jump_frames = 1;
            G.jump_floor_skip = 1;
            G.jump_start_y = G.py;
            enemy_se("Jamp_01");
        } else if (G.jumps < 2) {
            /* State_Pl_Jump.OnJumpBtn increments JumpCount.  Walking off a
             * ledge enters Jump with JumpCount 0, so PC allows two air
             * presses; the double-jump speed penalty only applies at 2. */
            G.pvy = JUMP_VEL;
            G.jumps++;
            G.jump_frames = 1;
            enemy_se("Jamp_01");
        }
    }
    /* State_Pl_Jump.OnJumpBtnDown re-applies PlayerJumpPre (velocity.y=6) on
     * each held physics frame for ten frames, exactly like the stage-select
     * hub.  Without this the in-stage jump was a fixed short hop. */
    if (in->jump && G.jump_frames > 0 && G.jump_frames <= 10) {
        if (!G.on_ground) G.pvy = JUMP_VEL;
        G.jump_frames++;
        if (G.jump_frames > 10) G.jump_frames = 0;
    }
    if (!in->jump) G.jump_frames = 0;
    G.pvy -= GRAVITY * dt;
    if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;

    /* The Vita layout separates the PC's single context attack into two
     * buttons: R1/R2 shoots from stand, run or air; L1/L2 is the close
     * attack (ground combo, or the jump attack in the air).  Cross stays
     * jump/confirm and never starts an attack. */
    if (in->attack_pressed) {
        if (!G.on_ground) {
            attack_reset_overlaps();
            G.pstate = PS_JUMP_ATK;
            G.pstate_t = 0;
            G.p_hit_done = 0;
            enemy_se("AtackSE");
        } else {
            enter_melee(PS_ATK1);
        }
    } else if (in->fire_pressed) {
        if (!G.on_ground) {
            enter_shot(PS_SHOT_AIR);
        } else if (fabsf(G.pvx) > 0.05f || in->mx != 0) {
            enter_shot(PS_SHOT_RUN);
        } else {
            enter_shot(PS_SHOT_STAND);
        }
    }
}

static void update_player_physics(float dt)
{
    int was_grounded = G.on_ground;
    float fall_vy = G.pvy;
    /* The ramp floor-skip covers only the rising part of a ground jump. */
    if (G.pvy <= 0.0f) G.jump_floor_skip = 0;
    float dx = G.pvx * dt, dy = G.pvy * dt;
    int steps = (int)(fmaxf(fabsf(dx), fabsf(dy)) / 0.035f) + 1;
    for (int i = 0; i < steps; i++) player_move(dx / steps, dy / steps);
    /* A takeoff that the body box cannot start (a low ceiling, or a wall at
     * the feet) must not leave her in the jump/fall pose.  PC keeps Stand
     * until the ground trigger exits, so restore that state when the press
     * did not move her off the floor. */
    if (G.jump_frames > 0 && !G.on_ground && G.pvy <= 0.0f &&
        fabsf(G.py - G.jump_start_y) < 0.005f) {
        float feet = G.py - PL_HH;
        float top = player_support_top_at_foot(G.px, feet, 0.06f, 0.06f);
        if (top > -10000.0f) {
            G.py = top + PL_HH;
            G.pvy = 0.0f;
            G.on_ground = 1;
            G.pstate = PS_STAND;
            G.jump_frames = 0;
            G.jump_floor_skip = 0;
            dbg_log("JUMPRESTORE t=%.3f px=%.3f py=%.3f on=%d pvy=%.2f pst=%d",
                    (double)G.time, (double)G.px, (double)G.py,
                    G.on_ground, (double)G.pvy, G.pstate);
        }
    }
    /* player_move already sub-steps every 0.035 units, so a normal fall can
     * never tunnel.  Only close the sub-cell gap here; the old 0.40 snap-down
     * teleported a jump onto any ledge inside that radius. */
    if (!G.on_ground && G.pvy < 0.0f && G.drop_t <= 0.0f) {
        /* State_Pl_Damage has no downward ground catch.  The 8 cm movement
         * catch plus the walkway query's 6 cm skirt landed the WhiteMon
         * launch four frames before the floor and cut the slide from 5.39 to
         * 5.13.  Use only one collision cell while the hit body is falling;
         * normal jumps keep the movement catch. */
        float cell_gap = G.stage.cell > 0.0001f ? G.stage.cell : 0.01f;
        settle_player_on_floor(G.pstate == PS_DAMAGE ? cell_gap : 0.08f, 0.0f);
    }
    /* The v5 foreground line is a walkway surface, not a solid tile.  When
     * she was already standing on it, a fractional gravity step can otherwise
     * clear on_ground and drop her to the raw grid ~10 px below, producing the
     * one-frame flicker this pass removes. */
    if (was_grounded && G.pvy <= 0.0f && !G.on_ground && G.drop_t <= 0.0f)
        settle_player_on_floor(player_slope_follow_drop(dt, 0.20f), 0.15f);
    /* While supported, keep the feet on one surface instead of letting the
     * gravity step clear on_ground and the recovery query restore it every
     * frame.  Allow the authored walkway to supply a small continuous lift;
     * otherwise only a surface at/below the feet can keep her grounded.
     * Walking off a real ledge clears support here and starts the fall. */
    if (G.on_ground && G.pvy <= 0.0f && G.drop_t <= 0.0f) {
        float feet = G.py - PL_HH;
        /* A downhill slope can put the next surface more than 0.12 below
         * the feet in one frame, which cleared on_ground and flashed the
         * Jump/Tyakuti pose.  Follow a sloped surface for about twice the
         * horizontal step; flat ground keeps the old 0.12 ledge boundary. */
        float max_drop = player_slope_follow_drop(dt, 0.12f);
        float top = player_support_top_at_foot(G.px, feet, 0.20f, max_drop);
        if (top > -10000.0f) {
            /* The walkway may be up to 0.20 above the feet, but never move
             * the standing body into an overhang.  If the lift is blocked,
             * keep her current height and grounded state rather than
             * embedding her in solid geometry. */
            if (top <= feet + 0.001f ||
                !pack_aabb_solid(&G.stage, G.px - PL_HW, top + 0.02f,
                                 G.px + PL_HW, top + 1.08f)) {
                G.py = top + PL_HH;
                G.pvy = 0.0f;
            }
        } else {
            G.on_ground = 0;
        }
    }
    /* A slope/lip can clear on_ground even though the support query now
     * finds the same floor at the feet.  The recovery above is skipped when
     * the previous frame already ended airborne, which left the player in
     * PS_JUMP with pvy 0 at the lip.  Re-settle a floor that is at or just
     * below the feet; a real fall deeper than 6 cm still continues. */
    if (!G.on_ground && G.pvy <= 0.0f && G.drop_t <= 0.0f)
        settle_player_on_floor(0.06f, 0.02f);
    /* Ledge catch fallback: if the narrow centre point is over air but the
     * body is touching a ledge, use that ledge as support.  This is one
     * global rule for every stage; it does not change the point support used
     * on slopes or normal landings.  Use the same authored step-up limit as
     * the grounded path.  Stage 3's hand-block ledges reach about 1.22, so
     * the old 0.24 catch left those ledges holding the fall pose until a
     * jump. */
    if (G.pstate != PS_DAMAGE && !G.on_ground && G.pvy <= 0.0f &&
        G.drop_t <= 0.0f) {
        float feet = G.py - PL_HH;
        float step_up = (G.stage_index == 2) ? STAGE3_LEDGE_STEP : 0.24f;
        float body_top = player_body_floor_top(feet, step_up, 0.06f);
        if (body_top > -10000.0f && body_top <= feet + step_up) {
            /* Stage 3's tall blocks make a dropoff look like a ledge to the
             * body-width fallback.  If the centre has a lower floor below,
             * let gravity reach it instead of snapping back to the lip. */
            float below = (G.stage_index == 2)
                ? player_support_top_at_foot(G.px, feet, 0.01f, 3.0f)
                : -10000.0f;
            if (G.stage_index != 2 || below <= -10000.0f ||
                below >= body_top - 0.02f) {
                G.py = body_top + PL_HH;
                G.pvy = 0.0f;
                G.on_ground = 1;
            }
        }
    }
    if (G.on_ground) {
        G.jumps = 0;
        G.pvy = 0;
    }
    if (!G.p_prev_ground && G.on_ground) {
        G.jump_frames = 0;
        /* A slope can briefly clear on_ground with pvy near zero.  Do not
         * arm the landing pose or the Tyakuti SE unless this was a real
         * airborne contact; the post-physics recovery below restores the
         * run/stand pose for the slope frame. */
        if (G.pstate == PS_JUMP && fall_vy < -0.5f) {
            /* The contact frame is drawn before the next update_normal().
             * Enter the landing pose and start Tyakuti now so that frame
             * cannot render the airborne sprite on top of the platform. */
            G.land_t = 0.17f;
            G.pstate = G.crouch ? PS_CROUCH :
                        (fabsf(G.pvx) > 0.05f ? PS_RUN : PS_STAND);
            G.pstate_t = 0.0f;
            /* Keep update_normal() from re-arming the same landing. */
            G.prev_on_ground = 1;
        }
        if (fall_vy < -0.5f)
            enemy_se("Jamp_Tyakuti");
    }
    G.p_prev_ground = G.on_ground;
    /* A slope can clear on_ground in update_normal() for one frame, then the
     * support query above puts the feet back on the same surface.  Without
     * this, that frame keeps PS_JUMP and draws the falling pose while the
     * player is walking the slope.  A real jump still has pvy > 0 here. */
    if (G.on_ground && G.pstate == PS_JUMP && G.pvy <= 0.0f) {
        G.pstate = G.crouch ? PS_CROUCH :
                    (fabsf(G.pvx) > 0.05f ? PS_RUN : PS_STAND);
        G.pstate_t = 0.0f;
        G.prev_on_ground = 1;
        /* p_prev_ground was set to 0 before this recovery.  Without this,
         * the next frame sees 0 -> 1 and fires a false landing/Tyakuti. */
        G.p_prev_ground = 1;
    }

    if (G.on_ground && fabsf(G.pvx) > 0.5f &&
        (G.pstate == PS_RUN || G.suberu_t > 0)) {
        /* Authored udonge_run PlaySe events: 0.250 s and 0.583 s in the
         * 0.667 s Run clip.  After the first event the next ones are 1/3 s
         * later, so subtract 1/3 s and keep the 0.250 s threshold.  While
         * SuberuFlame is active the PC replaces each footstep with Kutyu;
         * keep that replacement audible even when residual slide velocity
         * continues without a held direction. */
        G.foot_t += dt;
        if (G.foot_t >= 0.25f) {
            G.foot_t -= 1.0f / 3.0f;
            player_step_se();
        }
    } else {
        G.foot_t = 0;
    }
}

static void update_down_state(const Input *in, float dt)
{
    G.down_timer += dt;
    /* State_Pl_Down keeps the Rigidbody2D live: the hit knocks her down and
     * gravity brings the body to the floor while the escape gauge runs. */
    G.pvy -= GRAVITY * dt;
    if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
    if (G.on_ground) G.pvx *= expf(-10.0f * dt);
    update_player_physics(dt);
    /* GamePhase sets PlayerDownCount = 0 while FunbariFlame is live, and the
     * same zero-gauge branch then starts State_Pl_Jump with HP 1.  This is the
     * PC instant rescue after a non-capturing hit on an already-downed player,
     * not a second knockdown. */
    if (G.down_funbari > 0) {
        rescue_down_player();
        return;
    }
    /* PC State_Pl_Down otherwise has no rescue timer.  The gauge is the only
     * way out; enemies converging on the downed player are the threat. */
    if (in->left && !G.prev_left) {
        G.down_presses++;
        G.gauge_key_side = 1;
    }
    if (in->right && !G.prev_right) {
        G.down_presses++;
        G.gauge_key_side = 2;
    }
    if (G.down_presses >= G.down_need) {
        rescue_down_player();
        return;
    }
}

/* PC Enemy2_Jump turns bodyHitCollider off for the ten force frames; the
 * separate jumpHit collider is the only active hit shape then.  Model that
 * body-contact window for captures/damage. */
static int enemy_body_contact_on(const Enemy *e)
{
    if (!enemy_has_body(e->id)) return 0;
    if (!enemy_targetable(e)) return 0;   /* boss corpse: collider off */
    /* Enemy5/8's Body_Hit sits on the EnemyAtk layer in the prefab, so the
     * stationary nest and floor-bed hazards damage on contact like every
     * other body.  Only the frog's jump window switches Body_Hit off;
     * Body_Hit_Jump is the active shape for those ten frames. */
    if (e->id == 2 && e->ai_state == 1 && !e->on_ground && e->jump_frames <= 10)
        return 0;
    /* The NiseUdonge pop point disables its Body_Hit for one second. */
    if (e->id == 13 && e->spawn_cd > 0) return 0;
    return 1;
}

/* Player state machine continues while stopInputAction is set.  Feed it a
 * zeroed Input so ongoing attacks finish and locomotion returns to stand,
 * then apply the same physics/landing transition as normal play. */
static void update_player_cutscene(float dt)
{
    Input none;
    memset(&none, 0, sizeof(none));
    if (G.pstate == PS_SHOT_STAND || G.pstate == PS_SHOT_RUN ||
        G.pstate == PS_SHOT_AIR || G.pstate == PS_ATK1 ||
        G.pstate == PS_ATK2 || G.pstate == PS_JUMP_ATK) {
        update_attack(&none, dt);
        G.pvx = 0.0f;
        G.pvy -= GRAVITY * dt;
        if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
    } else if (G.pstate == PS_STAND || G.pstate == PS_RUN ||
               G.pstate == PS_JUMP || G.pstate == PS_CROUCH) {
        update_normal(&none, dt);
    } else {
        G.pvx = 0.0f;
        G.pvy -= GRAVITY * dt;
        if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
    }
    update_player_physics(dt);
    if (G.on_ground &&
        (G.pstate == PS_SHOT_AIR || G.pstate == PS_JUMP_ATK)) {
        G.pstate = PS_STAND;
        G.pstate_t = 0.0f;
    }
}

/* PC RedSlimeBullet.OnHitAction's increment branch: the player is already
 * in Face, InBody or Move, so a further ball raises redSlimeCount instead of
 * starting another engulf. */
static int red_slime_extra_hit(const Bullet *b)
{
    return !b->friendly && b->kind == 3 && G.h_active && G.h_world == 3 &&
           G.h_phase >= 0 && G.h_phase <= 2;
}

/* PC RedSlimeBullet.OnHitAction's remaining branch.  During
 * State_Pl_RedSlime_Output (H4-H6) none of IsLeverGacha, Face, Move or InBody
 * is true, so a further ball starts a fresh Face: redSlimeCount = 1, the H0
 * timer and gauge are reset, and the ball is released. */
static int red_slime_restart_hit(const Bullet *b)
{
    return !b->friendly && b->kind == 3 && G.h_active && G.h_world == 3 &&
           !G.h_break && G.h_phase >= 3 && G.h_phase <= 6;
}

static void restart_red_slime_h(void)
{
    G.h_t = 0.0f;
    G.h_phase = 0;
    G.red_count = 1;
    G.red_dmg_n = 0;
    /* Face.OnExit raises PlayerDownSetCount twice; the next Face uses that
     * raised set count, so the restarted gauge must not keep the old need. */
    G.h_need = G.down_need > 0 ? G.down_need : escape_press_need(5);
    G.h_presses = 0;   /* PlayerDownCount is reset by RedSlimeMoveStartAction */
    /* PC starts the restarted Face with the current Data.Hp, including 0. */
    G.h_hp = G.hp;
}

/* WhiteMonBullet.Update enables its PolygonCollider2D only while the
 * SpriteRenderer shows dmgSprite.  NowAnimeTime() is normalizedTime:
 * WhiteMonBullet_shot keys sprite 0 at 0.00 s and dmgSprite 1 at 0.08 s,
 * then releases at normalized 1.0 (0.16 s).  WhiteMonBullet_zannyo keys
 * dmgSprite 2 at 0.00 s and sprite 3 at 0.08 s, then releases at 0.56 s. */
static int white_parent_damage_active(const Bullet *b)
{
    if (b->kind != 9) return 0;
    if (b->vy == 8.0f) return b->age < 0.08f;
    return b->age >= 0.08f && b->age < 0.16f;
}

/* Both WhiteMon shots leave the bullet alive on contact and use one
 * OnTriggerEnter per overlap.  The parent's collider is enabled only while
 * its dmgSprite is shown; the air child's collider is always enabled. */
static void white_shot_player_contact(Bullet *b)
{
    if (!(b->kind == 6 || b->kind == 8 ||
          (b->kind == 9 && white_parent_damage_active(b)))) {
        b->player_touch = 0;
        return;
    }
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    int touch = overlaps(b->x + b->hit_ox, b->y + b->hit_oy,
                         b->hit_hw, b->hit_hh, pcx, pcy, phw, phh);
    if (touch && !b->player_touch && !G.h_active) {
        /* WhiteMonBullet/WhiteMonBulletAir set SuberuFlame before
         * EnemyHitPrecenter, so the 420-frame slip also starts while
         * DamageFlame/MutekiFlame blocks the damage. */
        G.suberu_t = 420;
        int owner = (b->owner >= 0 && b->owner < G.nenemies) ? b->owner : -1;
        int go = owner >= 0 ? G.enemies[owner].gameover : 0;
        player_damage(b->dmg, b->x, go, owner, 0);
    }
    b->player_touch = (unsigned char)(touch && !G.h_active);
}

static void update_bullets(float dt)
{
    /* During a world capture the player's collision is disabled.  Bullets keep
     * their physics/lifetimes (PC still ticks them), but cannot hit the pinned
     * player or change the capture actor's state. */
    int capture = G.h_world && G.h_active;
    for (int orb_i = 0; orb_i < 4; orb_i++)
        if (G.orb_hit_t[orb_i] > 0.0f) G.orb_hit_t[orb_i] -= dt;
    if (G.capture_lock_t > 0.0f) G.capture_lock_t -= dt;
    for (int pop_slot = 0; pop_slot < POP_EFFECT_SLOTS; pop_slot++)
        if (G.pop_t[pop_slot] > 0.0f) G.pop_t[pop_slot] -= dt;
    for (int i = 0; i < G.nbullets; i++) {
        Bullet *b = &G.bullets[i];
        if (b->kind == 9) {
            /* WhiteMonBullet.Update uses normalizedTime: the main shot
             * releases WhiteMonBulletAir at 0.5 (0.08 s) and the parent at
             * 1.0 (0.16 s); the 残尿 prefab fires on its first frame and
             * releases at 1.0 (0.56 s). */
            b->age += dt;
            if (!b->landed && b->age >= b->land_t) {
                b->landed = 1;
                int before = G.nbullets;
                /* WhiteMonBullet.SetAirPrefab uses the authored
                 * AirBulletPostion child, not the parent origin: main
                 * (3.202,-0.831), 残尿 (0.677,-0.745), mirrored by the
                 * monster's localScale.x. */
                float ax = (b->vy == 8.0f) ? 0.677f : 3.202f;
                float ay = (b->vy == 8.0f) ? -0.745f : -0.831f;
                float adir = (b->vx < 0.0f) ? -1.0f : 1.0f;
                spawn_bullet_ex(b->x + adir * ax, b->y + ay, b->vx, 0.0f,
                                0, b->dmg, (int)b->vy, 9.81f, b->owner);
                if (G.nbullets > before) {
                    Bullet *air = &G.bullets[G.nbullets - 1];
                    /* WhiteMonBullet_Air PolygonCollider2D: main
                     * x -1.216..+.054, y -.0304..+.6096; ZAir
                     * x -.514..+.086, y -.0312..+.6188.  Local x
                     * mirrors with the bullet's scale. */
                    if (air->kind == 8) {
                        air->hit_hw = 0.300f;
                        air->hit_hh = 0.325f;
                        air->hit_ox = adir * -0.214f;
                        air->hit_oy = 0.2938f;
                    } else {
                        air->hit_hw = 0.635f;
                        air->hit_hh = 0.320f;
                        air->hit_ox = adir * -0.581f;
                        air->hit_oy = 0.2896f;
                    }
                    air->life = 6.0f;
                }
            }
            /* This branch continues before the normal player-hit code, so
             * run the parent trigger here. */
            white_shot_player_contact(b);
            b->life -= dt;
            if (b->life <= 0.0f) {
                G.bullets[i] = G.bullets[--G.nbullets];
                i--;
            }
            continue;
        }
        if (b->landed) {
            /* The miss drawing is on the floor: hold the last frame for the
             * authored impact/landing window, then release the view. */
            b->land_t -= dt;
            if (b->land_t <= 0.0f) {
                G.bullets[i] = G.bullets[--G.nbullets];
                i--;
            }
            continue;
        }
        b->x += b->vx * dt;
        b->y += b->vy * dt;
        b->age += dt;
        if (!b->friendly && b->kind == 4) {
            float bs = boss2_hobaku_scale(b->age);
            b->hit_hw = 0.5255f * bs;
            b->hit_hh = 0.5245f * bs;
        }
        if (b->grav_delay > 0.0f) b->grav_delay -= dt;
        else if (b->gravity != 0.0f) b->vy -= b->gravity * dt;
        b->life -= dt;
        int remove = b->life <= 0;
        /* Requested parity addition: a player shot destroys Enemy7's purple
         * BomBullet before it reaches the player. */
        if (!remove && !capture && b->friendly) {
            for (int j = 0; j < G.nbullets; j++) {
                Bullet *o = &G.bullets[j];
                if (!red_ball_live(o)) continue;
                if (!overlaps_circle(o->x, o->y, 0.26f,
                                     b->x, b->y, b->hit_hw, b->hit_hh))
                    continue;
                /* Shooting the red slime's capture ball pops it before its
                 * contact check, so the player can defend by firing. */
                red_ball_pop(o);
                remove = 1;
                break;
            }
        }
        if (!remove && !capture && b->friendly) {
            for (int j = 0; j < G.nbullets; j++) {
                Bullet *o = &G.bullets[j];
                if (o->friendly || o->kind != 7 || o->life <= 0.0f) continue;
                if (o->owner < 0 || o->owner >= G.nenemies ||
                    G.enemies[o->owner].id != 7) continue;
                if (!overlaps_circle(o->x, o->y, 0.2808f,
                                     b->x, b->y, b->hit_hw, b->hit_hh))
                    continue;
                /* Do not swap either array entry during this loop.  Marking
                 * both lifetimes is index-safe; each bullet's normal removal
                 * then plays its own shot/orb impact effect. */
                o->life = 0.0f;
                remove = 1;
                break;
            }
        }
        /* WhiteMonBulletAir continues after a player hit, and a trigger enter
         * must register before its low collider reaches the floor. */
        if (b->kind == 6 || b->kind == 8)
            white_shot_player_contact(b);
        /* Its transform is ahead of its authored collider.  Testing the
         * transform made the main shot land on scenery the collider never
         * touched, before it could hit the player. */
        float chk_x = b->x, chk_y = b->y;
        if (!b->friendly && (b->kind == 6 || b->kind == 8)) {
            chk_x = b->x + b->hit_ox;
            chk_y = b->y + b->hit_oy - b->hit_hh;
        }
        if (pack_solid(&G.stage, chk_x, chk_y)) {
#ifdef UDONGE_PREVIEW
            dbg_log("shot hit stage x=%.3f y=%.3f age=%.3f", chk_x, chk_y, b->age);
#endif
            /* RedSlimeBullet and WhiteMonBulletAir keep their collision only
             * while flying: on the ground the PC disables it and plays the
             * miss/landing drawing before releasing the view. */
            if (!b->friendly &&
                (b->kind == 3 || b->kind == 6 || b->kind == 8)) {
                b->landed = 1;
                /* RedSlimeBullet plays "ground" (8 drawings at 12.5 fps)
                 * then "miss" (4 drawings, looping until its time reaches
                 * 1 s): 0.64 + 1.0 s.  WhiteMonBulletAir plays tyakudan for
                 * its authored second. */
                b->land_t = (b->kind == 3) ? 1.64f : 1.0f;
                b->vx = b->vy = 0.0f;
                b->gravity = 0.0f;
                b->hit_hw = b->hit_hh = 0.0f;
                continue;
            }
            remove = 1;
        }
        if (!remove && b->friendly) {
            /* StageWall is a 5 HP prop: any player shot or melee damages it,
             * and the wall has no contact damage. */
            for (int j = 0; j < G.nprops; j++) {
                Prop *p = &G.props[j];
                if (!p->active || p->type != 4) continue;
                float hw = p->w > 0.01f ? p->w * 0.5f : 0.24f;
                float hh = p->h > 0.01f ? p->h * 0.5f : 0.60f;
                if (!overlaps(b->x, b->y, b->hit_hw, b->hit_hh,
                              p->x, p->y, hw, hh))
                    continue;
                stage_wall_hit(p, b->x, b->y);
                remove = 1;
                break;
            }
        }
        if (!remove && !capture && b->friendly) {
            for (int j = 0; j < G.nenemies; j++) {
                Enemy *e = &G.enemies[j];
                if (e->dead || !enemy_body_enabled(e)) continue;
                if (!enemy_targetable(e)) continue;
                if (e->id == 7) {
                    if (enemy7_hit_cores(e, b->x, b->y, b->hit_hw, b->hit_hh, b->dmg)) {
                        remove = 1;
                        break;
                    }
                    /* The body is an invulnerable EnemyCollect (HP 99999).
                     * BulletHitEnemyPrecenter returns without a number and
                     * the bullet is released on the body collider. */
                    float bcx, bcy, bhw, bhh;
                    enemy_hitbox(e, &bcx, &bcy, &bhw, &bhh);
                    if (overlaps(b->x, b->y, b->hit_hw, b->hit_hh,
                                 bcx, bcy, bhw, bhh)) {
                        remove = 1;
                        break;
                    }
                    continue;
                }
                if (e->id == 13 && e->spawn_cd > 0) continue;
                int touch = enemy_body_hits_box(e, b->x, b->y,
                                                b->hit_hw, b->hit_hh);
                if (touch && e->hp >= 99999) {
                    /* Invulnerable authored bodies let the PC bullet pass
                     * through.  The floor tentacle bed is also excluded from
                     * the red hit flash: it is scenery, not a damageable
                     * target. */
                    if (e->id != 8) e->hit_flash_t = 0.14f;
                    continue;
                }
                if (touch && !enemy_has_body(e->id)) {
                    e->hit_flash_t = 0.14f;
                    continue;
                }
                if (touch) {
                    player_hit_enemy(e, b->dmg, 0, b->x, b->y);
                    remove = 1;
                    break;
                }
            }
        } else if (!remove &&
                   (!capture || red_slime_extra_hit(b) ||
                    red_slime_restart_hit(b))) {
            float pcx, pcy, phw, phh;
            player_body_box(&pcx, &pcy, &phw, &phh);
            /* RedSlimeBullet.OnHitAction: during Face, InBody or Move a
             * further red ball increments redSlimeCount and is released.  In
             * Output (H4-H6) the same hit instead resets the count to 1 and
             * starts a fresh Face. */
            int red_h_hit = red_slime_extra_hit(b);
            int red_h_restart = red_slime_restart_hit(b);
            /* The air shots' colliders are offset from their transforms. */
            int white = (b->kind == 6 || b->kind == 8);
            int player_hit = white ?
                overlaps(b->x + b->hit_ox, b->y + b->hit_oy,
                         b->hit_hw, b->hit_hh, pcx, pcy, phw, phh) :
                overlaps(b->x, b->y, b->hit_hw, b->hit_hh,
                         pcx, pcy, phw, phh);
            if (b->kind == 7) {
                /* BomBulletView's CircleCollider2D is radius .2808; a
                 * square test extended its reach to .397 on the diagonal. */
                player_hit = overlaps_circle(b->x, b->y, 0.2808f,
                                             pcx, pcy, phw, phh);
            }
            if (b->kind == 3) {
                /* RedSlimeBullet's CircleCollider2D is radius 0.26. */
                player_hit = overlaps_circle(b->x, b->y, 0.26f,
                                             pcx, pcy, phw, phh);
            }
            if (!white && (red_h_hit || red_h_restart) && player_hit) {
                /* PC RedSlimeBullet: the impact sound plays for both branches.
                 * Face/InBody/Move increment the count; Output restarts H. */
                enemy_se("red_bullet_impact");
                if (red_h_restart) restart_red_slime_h();
                else G.red_count++;
                remove = 1;
            } else if (!white &&
                       (G.invuln <= 0 || b->kind == 3 || b->kind == 4) &&
                       !G.h_active && player_hit) {
                /* The Boss 2 web and red-slime ball are grab attacks and
                 * start their authored H from the downed state as well. */
                if (b->kind == 3) {
                    enemy_se("red_bullet_impact");
                    G.h_pending = enemy_capture_scene(9);
                } else if (b->kind == 4) {
                    enemy_se("2boss_capture");
                    if (b->owner >= 0 && b->owner < G.nenemies)
                        start_world_capture(b->owner);
                    if (G.h_active && G.h_world == 1) {
                        /* start_world_capture already compacted the bullet
                         * array (it removes every kind-4/5 shot).  Removing
                         * this bullet again below decremented nbullets to -1;
                         * the next player shot then wrote bullets[-1] over
                         * nenemies.  After the escape the boss vanished and
                         * the room soft-locked.  The capture now owns the
                         * frame. */
                        return;
                    }
                } else if (G.down) {
                    int owner = (b->owner >= 0 && b->owner < G.nenemies)
                                    ? b->owner : -1;
                    /* WhiteMonBullet, WhiteMonBulletAir and Boss2Bullet
                     * call EnemyHitPrecenter.Apply with the overload that
                     * leaves EnemyCollect null.  Those shots cannot start
                     * FuckStart, so do not promote a downed hit on a
                     * capturable owner into its H scene; consume the shot.
                     * Every other owner ends the down attempt with that
                     * attacker's GameOver (Boss 1 bomb/arm -> 4, Enemy 7
                     * bombs/cores -> 0, worm nest/floor bed -> 1). */
                    int go = owner >= 0 ? G.enemies[owner].gameover : 0;
                    /* EnemyHitPrecenter was called with EnemyCollect null;
                     * every ordinary shot therefore starts Funbari, even
                     * when the shooter has a capture scene. */
                    player_damage(b->dmg, b->x, go, owner, 0);
                } else {
                    if (b->kind == 5) {                  /* Boss 2 web: 3 s */
                        G.web_t = 180;
                        G.web_vis_t = 180;
                    }
                    int owner = (b->owner >= 0 && b->owner < G.nenemies)
                                    ? b->owner : -1;
                    int go = owner >= 0 ? G.enemies[owner].gameover : 0;
                    player_damage(b->dmg, b->x, go, owner, 0);
                    if (b->kind == 5)
                        G.invuln = 5;  /* Boss2Bullet hardcodes MutekiFlame 5 */
                }
                remove = 1;
            }
        }
        if (remove) {
            if (b->friendly) {
                /* UdongeBullet.Release always calls SetHitFire(): instantiate
                 * MiniFire at the bullet and play ShotHit. */
                effect_burst(b->x, b->y, EFFECT_MINIFIRE);
                enemy_se("ShotHit");
            }
            if (!b->friendly && b->kind == 7) {
                /* BomBulletView.HitEvent spawns its hit effect at the impact. */
                int slot = G.orb_hit_i++ & 3;
                G.orb_hit_x[slot] = b->x;
                G.orb_hit_y[slot] = b->y;
                /* Enemy紫爆発: Smoke is the longest authored layer at 1.2 s. */
                G.orb_hit_t[slot] = 1.30f;
                /* BulletHitEffect.shotSeName on Enemy紫爆発 is GusBom. */
                enemy_se("GusBom");
            }
            G.bullets[i] = G.bullets[--G.nbullets];
            i--;
        }
    }
}

/* Enemy7's eye is a child at (-0.319, 3.174) from the body pivot.  The PC
 * Stand state offsets it toward the player by direction/10 every frame and
 * fires the bomb from eyeShotPos, not from the middle of the pillar. */
static void enemy7_eye_pos(Enemy *e, float *ex, float *ey)
{
    /* State_Enemy7_Stand fires from Enemy7View.eyeShotPostion, whose authored
     * local anchors are (-0.490,+2.990) for the first post and
     * (-0.450,+3.010) for Enemy7_2/Enemy7_1.  The eye sprite itself moves for
     * aiming, but the shot anchor does not.  e->y is the packed sprite centre,
     * 1.699 above the prefab root. */
    if (fabsf(e->x - 30.050f) < 0.30f) {
        *ex = e->x - 0.490f;
        *ey = e->y + 1.291f;
    } else {
        *ex = e->x - 0.450f;
        *ey = e->y + 1.311f;
    }
}

/* PenisEnemy_2 is authored at (-0.319, +3.174) from the body pivot, i.e.
 * dead centre of the 29x43 transparent eyehole baked into PenisEnemy_1's
 * 142x395 canvas.  It must be drawn before the body (PC sort orders: tip
 * -10, eye 0, body 1), so the body's opaque pixels clip it to the hole and
 * the eye can never spill onto the pillar's skin. */
static void enemy7_eye_sprite_pos(Enemy *e, float pivot_y, float *ex, float *ey)
{
    float bx = e->x - 0.319f;
    float by = pivot_y + 3.174f;
    /* State_Enemy7_Stand: base + NVector2.GetDirection(eye, player) / 10. */
    float dx = G.px - bx;
    float dy = (G.py - PL_HH) - by;
    float len = sqrtf(dx * dx + dy * dy);
    if (len > 0.0001f) {
        bx += dx / len * 0.1f;
        by += dy / len * 0.1f;
    }
    *ex = bx;
    *ey = by;
}

static void enemy_shoot(Enemy *e, float speed, int dmg, int kind)
{
    float a = atan2f(G.py + 0.3f - e->y, G.px - e->x);
    spawn_bullet_ex(e->x, e->y, cosf(a) * speed, sinf(a) * speed, 0, dmg, kind, 0.0f,
                    (int)(e - G.enemies));
    if (kind == 2) enemy_se("Dragon_Attack_1");
    else enemy_se("N_Shot_S");
}

/* State_Boss1_Stand's AttackShotAction: a BomBulletView is placed at the
 * boss transform, aimed at the player + 0.3, with the prefab's speed 5 and
 * no gravity.  The damage is Enemy4's Atk and the impact uses BomBullet's
 * hit effect/sound. */
static void boss1_shoot_bomb(Enemy *e, int dmg)
{
    float a = atan2f(G.py + 0.3f - e->y, G.px - e->x);
    spawn_bullet_ex(e->x, e->y, cosf(a) * 5.0f, sinf(a) * 5.0f,
                    0, dmg, 7, 0.0f, (int)(e - G.enemies));
    /* BombBulletView.shotSeName is N_Shot_S in the authored prefab. */
    enemy_se("N_Shot_S");
}

static void boss1_path_pos(float seconds, float *x, float *y);
static void boss1_spawn_arm(Enemy *boss, int right);

/* RedSlimeBullet: mass 1, gravityScale 2 (19.62), one AddForce at the 0.02 s
 * physics step with Random(-200, 200) and Random(200, 400), i.e. a launch of
 * (+-4, 4..8) u/s.  The pooled view is placed at bulletPositon, authored at
 * (-0.028, 1.243) from the prefab root, under the slime's 0.42 pivot. */
static void red_slime_ball(Enemy *e, int dmg)
{
    float root = e->y - e->h * 0.42f;
    float bx = e->x + (float)e->dir * -0.028f;
    float by = root + 1.243f;
    float vx = ((float)(rand() % 401) - 200.0f) * 0.02f;
    float vy = (200.0f + (float)(rand() % 201)) * 0.02f;
    spawn_bullet_ex(bx, by, vx, vy, 0, dmg, 3, 19.62f,
                    (int)(e - G.enemies));
    enemy_se("red_Bullets_Fired");
}

/* WhiteMonBullet is a one-second ejaculation drawing at the mouth
 * (白弾ショット：ポジション, (0.505, 1.038) from the prefab root); its own
 * Update releases WhiteMonBulletAir from airBulletPositon at 0.5 s, or on
 * the first frame for the 残尿 prefab.  The air prefab's shotVector2 is
 * (3, 0) for the main shot and (2, 0) for the 残尿 one, scaled by the
 * monster's facing and simulated under gravityScale 1. */
static void white_mon_shot(Enemy *e, int dmg, int zannyo)
{
    float root = e->y - e->h * 0.254888f;
    float bx = e->x + (float)e->dir * 0.505f;
    float by = root + 1.038f;
    int before = G.nbullets;
    /* vx is the air child's authored speed and vy its kind (6 main, 8 残尿):
     * the stationary parent never uses them itself. */
    spawn_bullet_ex(bx, by, (float)e->dir * (zannyo ? 2.0f : 3.0f),
                    (float)(zannyo ? 8 : 6), 0, dmg, 9, 0.0f,
                    (int)(e - G.enemies));
    if (G.nbullets > before) {
        Bullet *b = &G.bullets[G.nbullets - 1];
        /* WhiteMonBullet PolygonCollider2D: main x .024..3.104,
         * y -.7776..-.0076; zannyo x -.046..1.284, y -.7176..+.0524.
         * Local x mirrors with the monster's localScale.x. */
        if (zannyo) {
            b->hit_hw = 0.665f; b->hit_hh = 0.385f;
            b->hit_ox = (float)e->dir * 0.619f; b->hit_oy = -0.3326f;
        } else {
            b->hit_hw = 1.540f; b->hit_hh = 0.385f;
            b->hit_ox = (float)e->dir * 1.564f; b->hit_oy = -0.3926f;
        }
        b->life = zannyo ? 0.56f : 0.16f;   /* normalizedTime 1.0 */
        b->land_t = zannyo ? 0.0f : 0.08f;  /* air child timing */
    }
}

static void update_enemy(Enemy *e, float dt)
{
    if (e->hit_flash_t > 0.0f) e->hit_flash_t -= dt;
    for (int i = 0; i < 2; i++)
        if (e->core_flash_t[i] > 0.0f) e->core_flash_t[i] -= dt;
    if (e->death_t > 0.0f) e->death_t -= dt;
    if (e->dead || !e->active) return;
    /* Stage1Boss.BossEndEffect disables rb2d and the state machine while the
     * corpse waits for the 2.7 s explosion. */
    if (e->boss && G.boss_state == 3) return;
    enemy_knockback_step(e, dt);
    if (e->anim_t < 0.0f) e->anim_t = 0;
    e->anim_t += dt;

    int id = e->id;
    const EnemyStat *st = stat_for(id);
    int atk = st ? st->atk : 10;

    /* PC FuckStart disables the player collider (and GamePhase disables the
     * down-search colliders), so other enemies never receive a new PlayerSeach
     * Stay during the close-up.  A tentacle/slime that was already chasing is
     * put back in Stand once at capture start; from then on they must not
     * re-enter attack/move, a frog must not start another jump, a nest must not
     * pop a worm, and shooters must not start a new shot.  Keep authored
     * landing physics for anything already in the air. */
    if ((G.h_world == 1 || G.h_world == 2) && G.h_active) {
        switch (id) {
        case 1:
        case 3:
            e->ai_state = 0;
            e->ai_t = 0.0f;
            enemy_gravity(e, dt);
            return;
        case 2:
            if (!e->on_ground) {
                e->x += e->vx * dt;
                enemy_gravity(e, dt);
            } else {
                e->ai_state = 0;
                e->ai_t = 0.0f;
            }
            return;
        case 5:
            /* WarmOutFlame only ticks from OnPlayerSeachStay. */
            e->ai_state = 0;
            return;
        case 7:
        case 10:
            e->ai_state = 0;
            e->atk_wait = 0;
            e->wait_frames = 0;
            enemy_gravity(e, dt);
            return;
        case 9:
            e->ai_state = 0;
            e->atk_wait = 0;
            e->wait_frames = 0;
            if (!e->on_ground) {
                e->x += e->vx * dt;
                enemy_gravity(e, dt);
            } else {
                e->ai_t = 0.0f;
            }
            return;
        case 11:
            /* State_Spider_walk only starts from OnPlayerSeachStay. */
            e->ai_state = 0;
            e->walk_frames = 0;
            e->wait_frames = 0;
            if (!e->on_ground) enemy_gravity(e, dt);
            return;
        default:
            break;
        }
    }

    /* PC enemies stay in Stand until the player reaches their search area.
     * Gate the timers so off-screen frogs/nests do not act from level load. */
    float search_x = (id == 7) ? 10.0f : 8.5f;
    if (G.down && (id == 3 || id == 6)) search_x = 9.7f;
    /* Tentacles lash in place from Stand (state 1); DrawNear (state 2) is
     * the downed-player chase.  Keep both states running at the search edge. */
    int tentacle_down_chase = (G.down && id == 1);
    int keep_active = (id == 1 &&
                       (e->ai_state == 1 || e->ai_state == 2)) ||
                      (id == 2 && (e->ai_state == 1 || e->ai_state == 3 ||
                                   !e->on_ground)) ||
                      /* The Stage-2 states finish what they started: an
                       * attack/shot/walk does not freeze at the search edge. */
                      (id == 9 && e->ai_state != 0) ||
                      (id == 10 && (e->ai_state == 1 || e->atk_wait > 0 ||
                                    e->phase != 0)) ||
                      (id == 11 && (e->ai_state == 1 || !e->on_ground ||
                                    (e->variant == 1 && e->phase == 0)));
    if (!e->boss && id != 7 && id != 8 && id != 13 &&
        !tentacle_down_chase && fabsf(G.px - e->x) > search_x &&
        (id != 2 || e->on_ground) && !keep_active) {
        e->ai_t = 0;
        return;
    }
    e->ai_t += dt;

    switch (id) {
    case 1: /* tentacle: PC State_Enemy1_Stand starts Attack on
             * PlayerSeach_Stay; Attack lashes in place and exits to Stand on
             * search exit, or to DrawNear when the player is down.  DrawNear
             * always moves at MoveCharaX(1) until the down search exits. */
        if (e->spawn_cd < 0) break; /* embedded decorative opening tentacle */
        {
            int search = !G.down && enemy_player_search_hit(e);
            int down_search = G.down && enemy_down_search_hit(e);
            float dx = G.px - e->x;

            if (e->ai_state == 2) {           /* DrawNear */
                if (!down_search) {
                    e->ai_state = 0;
                    e->ai_t = 0.0f;
                    e->anim_t = 0.0f;
                } else {
                    e->dir = (dx < 0.0f) ? -1 : 1;
                    enemy_move_x(e, (float)e->dir * 1.0f * dt);
                    enemy_gravity(e, dt);
                }
                break;
            }

            if (e->ai_state == 1) { /* Attack */
                float dur = 12.0f / 10.34f;
                /* AttackHit is enabled from 0.500 s to 0.667 s.  Its authored
                 * box is 0.947x0.837 at root+(-1.032,0.637); the packed
                 * sprite centre is 0.322 left of that root. */
                if (e->ai_t >= 0.5f && e->ai_t <= 0.667f) {
                    float cx = e->x + 0.322f + e->dir * 1.0318f;
                    enemy_melee_player(cx, e->y - 0.3747f, 0.4733f, 0.4184f,
                                       atk, e->x, e->gameover,
                                       (int)(e - G.enemies));
                }
                while (e->ai_t >= dur) {
                    e->ai_t -= dur;
                    /* PC Attack samples facing only at normalizedTime's
                     * 1/30 s loop-boundary gate, never every frame. */
                    e->dir = (dx < 0.0f) ? -1 : 1;
                    if (down_search) {
                        e->ai_state = 2;
                        e->ai_t = 0.0f;
                        e->anim_t = 0.0f;
                        break;
                    }
                    if (!search) {
                        e->ai_state = 0;
                        e->ai_t = 0.0f;
                        e->anim_t = 0.0f;
                        break;
                    }
                }
                if (!e->on_ground) enemy_gravity(e, dt);
                break;
            }

            /* Stand */
            if (down_search) {
                e->ai_state = 2;
                e->ai_t = 0.0f;
                e->anim_t = 0.0f;
            } else if (search) {
                e->ai_state = 1;
                e->ai_t = 0.0f;
                e->anim_t = 0.0f;
                e->dir = (dx < 0.0f) ? -1 : 1;
            }
            if (!e->on_ground) enemy_gravity(e, dt);
        }
        break;
    case 8: /* tentacle bed: stationary floor hazard */
        break;
    case 2: /* frog: Stand -> Jump, then the Jump state's 180-frame timer
             * re-plays frog_jump_1 and hops again.  Landing does not return to
             * Stand, so the cadence is much slower than a stand-to-jump loop. */
        if (e->ai_state == 3) {
            /* Jump.OnUpdate returns while NowAnimeName == frog_jump_1
             * (0.35 s), then the force frames begin.  e->ai_t was advanced
             * once by the common enemy update. */
            if (e->ai_t >= 0.35f) {
                /* State_Enemy2_Jump latches _muki on the first update after
                 * frog_jump_1, using the player position at that time. */
                e->dir = (G.px < e->x) ? -1 : 1;
                e->vx = e->vy = 0.0f;
                e->jump_frames = 0;
                e->on_ground = 0;
                e->ai_state = 1;
                e->ai_t = 0;
                e->anim_t = 0;
            }
        } else if (e->ai_state == 1) {
            e->jump_frames++;
            /* State_Enemy2_Jump checks _jumpFlame > 180 on every update,
             * not only while grounded. */
            if (e->jump_frames > 180) {
                e->jump_frames = 0;
                e->ai_state = 3;
                e->ai_t = 0;
                e->anim_t = 0;
                break;
            }
            if (e->jump_frames < 10) {
                /* AddForce(40,180) on mass 5: nine updates, because
                 * _jumpFlame++ happens before the < 10 test.  PC applies the
                 * force even while the body is still touching the floor. */
                e->vx += 8.0f * e->dir * dt;
                e->vy += 36.0f * dt;
                e->on_ground = 0;
            }
            if (!e->on_ground) {
                e->x += e->vx * dt;
                enemy_gravity(e, dt);
                if (e->on_ground) e->anim_t = 0;
            } else if (e->jump_frames > 10 && e->anim_t >= 0.08f) {
                /* PC State_Enemy2_Jump faces the player while frog_stand is
                 * showing, after the one-frame jump_3 landing. */
                e->dir = (G.px < e->x) ? -1 : 1;
            }
        } else if (!e->on_ground) {
            /* A hit can knock the standing frog off the floor.  Stand has no
             * locomotion of its own, so without gravity it hung in the air
             * and never reached the search check again. */
            enemy_gravity(e, dt);
        } else if (enemy_player_search_hit(e)) {
            /* State_Enemy2_Stand.OnPlayerSeachStay starts Jump.  Its force is
             * applied after the 0.35 s frog_jump_1 drawing. */
            e->dir = (G.px < e->x) ? -1 : 1;
            e->vx = e->vy = 0.0f;
            e->jump_frames = 0;
            e->ai_state = 3;
            e->ai_t = 0;
            e->anim_t = 0;
        }
        break;
    case 3: /* blue slime: PC Stand plays stand; once the player enters its
             * search area it switches to Move, which plays the authored
             * "attack" crawl clip and moves continuously toward her. */
        if (G.down) {
            /* OnDownPlayerSeachEnter starts Move from Stand; Move only exits
             * on OnDownPlayerSeachExit.  Any slime that reaches her starts the
             * capture, regardless of which monster caused the knockdown. */
            if (enemy_down_search_hit(e)) {
                e->ai_state = 1;
                e->dir = (G.px < e->x) ? -1 : 1;
                enemy_move_x(e, e->dir * 1.0f * dt);
                enemy_gravity(e, dt);
            } else {
                e->ai_state = 0;
                e->ai_t = 0;
            }
            break;
        }
        if (e->ai_state == 0) {
            if (enemy_player_search_hit(e)) {
                e->ai_state = 1;
                e->ai_t = 0;
            }
        } else if (enemy_player_search_hit(e)) {
            /* MoveCharaX(1) until OnPlayerSeachExit. */
            e->dir = (G.px < e->x) ? -1 : 1;
            enemy_move_x(e, e->dir * 1.0f * dt);
            enemy_gravity(e, dt);
        } else {
            e->ai_state = 0;
            e->ai_t = 0;
        }
        break;
    case 5: /* worm nest: PC State_Enemy5_Stand pops a worm out of the top
             * every WarmOutSpanFlame=120 frames while the player is in its
             * search area, with rigidbody velocity (±1, 5).  The nest itself
             * has no PlayAnime call and stays on sprite `leech 0`; changing
             * to a spawn clip here was the source of the visible flicker. */
        /* PC PlayerSeach_Hit overlaps the player's actual Body_Hit box
         * (0.26 x 1.08 standing, 30% Y when down), not a point at her feet
         * and not the shorter movement probe. */
        float pcx, pcy, phw, phh;
        player_body_box(&pcx, &pcy, &phw, &phh);
        if (fabsf(pcx - (e->x + E5_SEARCH_X_OFFSET)) >
                E5_SEARCH_HW + ENEMY_AGGRO_PAD_X + phw ||
            fabsf(pcy - (e->y + E5_SEARCH_Y_OFFSET)) >
                E5_SEARCH_HH + ENEMY_AGGRO_PAD_Y + phh) {
            e->ai_state = 0;
            e->ai_t = 0.0f;
            break;
        }
        if (e->spawn_cd <= 0) {
            int worms = 0;
            int nest = (int)(e - G.enemies);
            for (int i = 0; i < G.nenemies; i++)
                if (!G.enemies[i].dead && G.enemies[i].id == 6 &&
                    G.enemies[i].spawner == nest) worms++;
            if (worms < 3) {
                /* Enemy5View.outPopupPostion is the prefab child
                 * EnemyPopPoint at local (0.115, 0.884). */
                Enemy *w = spawn_enemy_at(6, e->x + E5_POP_X_OFFSET,
                                          e->y + E5_POP_Y_OFFSET);
                if (w) {
                    w->spawner = nest;
                    w->dir = (G.px < w->x) ? -1 : 1;
                    w->vx = (float)w->dir;   /* PC velocity.x = ±1 */
                    w->vy = 5.0f;             /* PC velocity.y = 5 */
                    w->on_ground = 0;
                    w->ai_state = 1;
                }
            }
            e->spawn_cd = 120;
        } else {
            e->spawn_cd -= (int)(dt * 60.0f);
        }
        break;
    case 6: /* worm: PC Jump -> Move.  The spawned rigidbody starts at 5 m/s
             * upward and walks toward the player once it lands. */
        if (!e->on_ground) {
            e->ai_state = 1;
            e->x += e->vx * dt;
            enemy_gravity(e, dt);
            if (e->on_ground) { e->ai_state = 0; e->ai_t = 0; }
        } else {
            e->dir = (G.px < e->x) ? -1 : 1;
            enemy_move_x(e, e->dir * 1.0f * dt);
            enemy_gravity(e, dt);
        }
        break;
    case 7: /* Enemy7: stationary weakpoint prefab. */
        if (e->ai_state == 5) {
            /* State_Enemy7_Break: startBreakPoint..endBreakPoint divided into
             * five points, one burst every ten fixed frames; the fifth uses
             * effectPrefab.bigBreak and releases the prefab that frame. */
            while (e->phase < 5 &&
                   e->ai_t >= (float)(e->phase + 1) * 10.0f / 60.0f) {
                /* OnEnter: saPostion = end - start; vector = saPostion / 5;
                 * breakPoints[i] = start + vector * i.  The fifth point is
                 * therefore start + 4/5 of the authored span, not the end. */
                float x0 = e->x;
                float x1 = e->x + ((e->x < 45.0f) ? -0.090f : 0.0f);
                float y0, y1;
                if (e->x < 45.0f) {
                    y0 = e->y - 0.8645f;
                    y1 = e->y + 1.8615f;
                } else {
                    y0 = e->y - 1.6985f;
                    y1 = e->y + 1.5355f;
                }
                float u = (float)e->phase / 5.0f;
                float bx = x0 + (x1 - x0) * u;
                float by = y0 + (y1 - y0) * u;
                if (e->phase == 4) enemy_big_break_burst(bx, by);
                else enemy_break_burst(bx, by);
                e->phase++;
                if (e->phase == 5) { e->dead = 1; e->death_t = 0.0f; }
            }
            break;
        }
        {
            /* PlayerSeach_Hit is centred on the prefab root, not the packed
             * sprite centre, and differs between the three authored posts. */
            float sh = fabsf(e->x - 118.370f) < 0.30f ? 6.116f :
                       (fabsf(e->x - 61.280f) < 0.30f ? 5.861f : 6.763f);
            float pcx, pcy, phw, phh;
            player_body_box(&pcx, &pcy, &phw, &phh);
            int searching = fabsf(pcx - e->x) <
                                4.2f + ENEMY_AGGRO_PAD_X + phw &&
                            fabsf(pcy - (e->y + E7_ROOT_Y_OFFSET)) <
                                sh * 0.5f + ENEMY_AGGRO_PAD_Y + phh;
            if (searching) {
                e->dir = (G.px < e->x) ? -1 : 1;
                if (e->spawn_cd > 0) e->spawn_cd--;
                if (e->spawn_cd <= 0) {
                    float ex, ey;
                    enemy7_eye_pos(e, &ex, &ey);
                    /* State_Enemy7_Stand aims at player.transform.position +
                     * (0,0.3).  The player transform is the feet anchor. */
                    float a = atan2f(G.py - PL_HH + 0.3f - ey, G.px - ex);
                    spawn_bullet_ex(ex, ey, cosf(a) * 5.0f, sinf(a) * 5.0f,
                                    0, atk, 7, 0.0f,
                                    (int)(e - G.enemies));
                    enemy_se("N_Shot_S");
                    e->spawn_cd = 120;
                }
            }
        }
        break;
    case 9: { /* red slime: State_RedSlime_Stand walks toward the player with
               * MoveCharaX(1) after its wait; touching her body starts
               * State_RedSlime_Attack, which never moves and fires the
               * authored random-force balls from bulletPositon. */
        if (e->ai_state == 1) {           /* Attack: stationary */
            /* 14 drawings over 1.833 s at 7.636 fps.  OnUpdate decrements
             * _atkCounter once per 60 Hz update while one of atkFlameSprites
             * (RedSlime 19/20/21 = indices 8..10) is showing, fires at <= 0
             * and resets the counter to 4. */
            int idx = (int)(e->anim_t * 7.636f);
            if (idx >= 8 && idx <= 10) {
                if (--e->atk_count <= 0) {
                    e->atk_count = 4;
                    red_slime_ball(e, atk);
                }
            }
            if (e->anim_t >= 1.825f) {    /* exitTime 0.9957 of 1.833 s */
                e->ai_state = 0;
                e->anim_t = 0.0f;
                /* State_RedSlime_Attack exits into
                 * State_RedSlime_Stand(_collect, 60). */
                e->wait_frames = 60;
            }
            break;
        }
        if (e->ai_state == 2) {           /* Jump: AddForce(0, 1500) */
            e->x += e->vx * dt;
            enemy_gravity(e, dt);
            if (e->on_ground) {
                /* State_RedSlime_Jump.OnGroundHit: jamp_down, then
                 * _grdCngFlame = 60 */
                e->ai_state = 3;
                e->anim_t = 0.0f;
                e->wait_frames = 60;
            }
            break;
        }
        if (e->ai_state == 3) {           /* jamp_down hold */
            if (e->wait_frames > 0) e->wait_frames--;
            if (e->wait_frames <= 0) {
                e->ai_state = 0;
                e->anim_t = 0.0f;
            }
            break;
        }
        /* Stand */
        if (e->wait_frames > 0) {
            /* Stand(60) only counts inside PlayerSeach_Stay. */
            if (enemy_player_search_hit(e)) e->wait_frames--;
            break;
        }
        if (!e->on_ground) { enemy_gravity(e, dt); break; }
        if (!enemy_player_search_hit(e)) break;
        {
            /* OnPlayerSeachStay: face the player and walk at 1 u/s.  The
             * authored attack trigger (attackPlayerCol2D) is body-sized. */
            enemy_face_toward(e, G.px);
            enemy_move_x(e, (float)e->dir * 1.0f * dt);
            /* PC's x40 Ground判定 is at the authored root y -12.39; the
             * packed stage has no matching floor there, only the lower egg
             * foreground.  Keep the authored shelf while grounded instead of
             * pulling the slime into that foreground. */
            if (e->id != 9) enemy_gravity(e, dt);
            if (!G.down && red_slime_attack_hit(e)) {
                e->ai_state = 1;
                e->anim_t = 0.0f;
                e->atk_count = 2;         /* _atkCounter = 2 on enter */
                break;
            }
        }
        /* GameSceneBase calls OnPlayerJumpCk on every enemy when the jump
         * button goes down; State_RedSlime_Stand answers 50% of the time
         * with AddForce(0, 1500) on its mass-5 body. */
        if (G.jump_event && (rand() & 1)) {
            e->vx = (float)e->dir * 1.0f;
            e->vy = 6.0f;
            e->on_ground = 0;
            e->ai_state = 2;
            e->anim_t = 0.0f;
        }
        break;
    }
    case 10: { /* white creature: State_WhiteMon_Stand never walks.  Entering
                * playerSeachHit arms a 300-frame charge; the Shot state fires
                * the main air bullet on WhiteMon 23 and the 残尿 one on
                * WhiteMon 26, and Stand(120) follows. */
        if (e->ai_state == 1) {           /* Shot */
            int idx = (int)(e->anim_t * 9.5238f);
            if (!(e->shot_flags & 1) && idx >= 8) {
                e->shot_flags |= 1;
                enemy_se("white_Ejaculation_Bullets");
                white_mon_shot(e, atk, 0);
            }
            if (!(e->shot_flags & 2) && idx >= 11) {
                e->shot_flags |= 2;
                white_mon_shot(e, atk, 1);
            }
            if (e->anim_t >= 2.1f) {      /* WhiteMon_shot 20 frames @9.52 */
                e->ai_state = 0;
                e->anim_t = 0.0f;
                e->wait_frames = 120;     /* Stand(120) */
            }
            break;
        }
        /* Stand.  State_WhiteMon_Stand.OnUpdate returns during _waitFlame
         * before it reads the player or updates localScale, so the shot pose
         * holds its facing through the entire 120-frame wait.  Facing before
         * that wait made the port turn the monster behind the player as soon
         * as the shot ended, which read as a backwards shot. */
        if (e->wait_frames > 0) { e->wait_frames--; break; }
        /* State_WhiteMon_Stand compares the transforms directly, with no
         * dead band: player.x > enemy.x is localScale +1, otherwise -1. */
        e->dir = (G.px > e->x) ? 1 : -1;
        /* OnPlayerSeachEnter only arms the charge on the enter edge: once
         * the shot ends, a new Stand(120) starts with atkFlame 0 and will
         * not fire again until the player leaves and re-enters the search. */
        {
            int in_search = enemy_player_search_hit(e);
            if (!in_search) e->phase = 0;
            else if (!e->phase) {
                e->phase = 1;
                if (e->atk_wait <= 0) e->atk_wait = 300;
            }
        }
        if (e->atk_wait > 0) {
            /* PC State_WhiteMon_Stand.OnUpdate starts the Shot while
             * _atkWaitFlame is still > 0, not when it reaches 0.  The 300 is
             * therefore a one-frame arm, not a five-second charge; the old
             * port waited the full 300 frames, which made the WhiteMon shoot
             * far later than the PC.  Clear the field so the next Stand(120)
             * starts unarmed, exactly like the new PC state instance. */
            e->atk_wait = 0;
            e->ai_state = 1;
            e->anim_t = 0.0f;
            e->shot_flags = 0;
        }
        enemy_gravity(e, dt);
        break;
    }
    case 11: { /* spider: State_Spider_fall hangs StartFallFlg spiders from
                * their hinge until playerSearchFall, then CngSpiderFall drops
                * them; ground spiders enter wait(0) at once.  State_Spider_walk
                * moves at 2.25 u/s (MoveCharaX 1.5 x speed 1.5) for
                * Random.Range(30, 60) frames, then wait(60); a landing enters
                * wait(30). */
        if (e->variant == 1 && e->phase == 0) {
            /* Hanging: the PC hinge holds the authored height and the line
             * renderer draws the web.  State_Spider_fall drops the spider
             * when the player enters playerSearchFall or when its web is
             * destroyed. */
            e->on_ground = 0;
            e->vy = 0.0f;
            if (spider_player_fall_hit(e)) {
                e->phase = 1;   /* CngSpiderFall: hinge off, line hidden */
                e->ai_state = 2;
            }
            break;
        }
        if (!e->on_ground && e->ai_state != 1) {
            e->ai_state = 2;
            /* User-requested hop: every Stage-2 small spider uses the
             * frog's exact 9-frame force (AddForce 40*dir, 180 on mass 5),
             * but keeps its own walk/fall art.  phase bit 4 marks this hop so
             * a normal web drop still falls straight down. */
            if ((e->phase & 4) && e->jump_frames < 9) {
                e->vx += 8.0f * (float)e->dir * dt;
                e->vy += 36.0f * dt;
                e->jump_frames++;
            }
            if (e->vx != 0.0f) {
                float old_x = e->x;
                enemy_move_x(e, e->vx * dt);
                if (fabsf(e->x - old_x) < fabsf(e->vx * dt) * 0.5f)
                    e->vx = 0.0f;
            }
            enemy_gravity_walkway(e, dt);
            if (e->on_ground) {
                e->ai_state = 0;
                /* State_Spider_fall.OnGroundHit -> wait(30) for a dropped
                 * spider; a ground spider's OnEnter goes straight to wait(0).
                 * A hop also lands into wait(30), like the frog's landing. */
                e->wait_frames = (e->variant == 1 || (e->phase & 4)) ? 30 : 0;
                e->phase = 2;
                e->vx = 0.0f;
                e->jump_frames = 0;
                e->anim_t = 0.0f;
            }
            break;
        }
        if (e->ai_state == 1) {           /* walk */
            enemy_spider_climb_x(e, (float)e->dir * 2.25f * dt);
            /* Use the floor directly, not the body AABB: the authored spawn
             * can overlap a web/ceiling collider and otherwise never drops. */
            enemy_gravity_walkway(e, dt);
            if (e->walk_frames > 0) e->walk_frames--;
            if (e->walk_frames <= 0) {
                e->ai_state = 0;
                e->wait_frames = 60;      /* wait(60) */
                e->anim_t = 0.0f;
            }
            break;
        }
        /* wait */
        if (e->wait_frames > 0) e->wait_frames--;
        if (e->atk_wait > 0) e->atk_wait--;
        if (e->wait_frames <= 0 && enemy_player_search_hit(e)) {
            if (e->spider_hop && e->atk_wait <= 0) {
                /* Every Stage-2 small spider hops at the player on a normal
                 * approach.  Latch facing now; the 9 frog-force frames run in
                 * the airborne branch above. */
                e->dir = (G.px < e->x) ? -1 : 1;
                e->vx = 0.0f;
                e->vy = 0.0f;
                e->jump_frames = 0;
                e->on_ground = 0;
                e->ai_state = 2;
                e->phase |= 4;
                e->atk_wait = 60;
                e->anim_t = 0.0f;
                break;
            }
            e->ai_state = 1;
            e->walk_frames = 30 + rand() % 30;   /* Random.Range(30, 60) */
            /* State_Spider_walk.OnEnter latches _walkPlusFlg once and keeps
             * that facing for the whole walk. */
            e->dir = (G.px < e->x) ? -1 : 1;
            e->anim_t = 0.0f;
        }
        break;
    }
    case 15: /* spider web: 1 HP static barrier, contact damage only */
        break;
    case 12: { /* Boss 2: State_Boss2_Wait/Attack/Jump/Fall/Move/NearAttack.
                * Authored prefab values (level6 ◆BossView◆, sharedassets6
                * clips): PlayerSeach_Hit 3.441x4.266 at (-1.1239,+0.9848)
                * from the root, shot points ShotPostion/Atk1..3Point at
                * (-1.467,+0.990), (-1.330,+1.520), (-1.467,+0.486),
                * hobaku point 捕縛弾Postion (-1.834,+0.449), jump points
                * y=3.24 with x -3.00/+3.014, Boss2Bullet speed 150 at mass 1
                * (AddForce => 150*0.02 = 3 u/s), and the J clip lifts on its
                * boss_2 3 key at 0.49 s. */
        float foot = e->h * 0.38f;   /* sprite centre -> prefab root */
        if (e->ai_state == BOSS2_ATTACK) {
            int i = (e->phase < 0 || e->phase > 2) ? 0 : e->phase;
            /* The prefab Rigidbody2D is dynamic with gravityScale 4 and only
             * rotation frozen, so it falls whenever no state cancels it. */
            enemy_gravity_g(e, dt, 39.24f);
            if (!e->boss2_shot && e->ai_t >= BOSS2_A_SHOT[i]) {
                e->boss2_shot = 1;
                /* shotPostion is the shot frame of that A clip; the bullet
                 * inherits the boss's scale (direction) and starts at
                 * speed*dt = 150*0.02 with gravityScale 0 for one second. */
                spawn_bullet_ex(e->x + (float)e->dir * BOSS2_A_DX[i],
                                e->y - foot + BOSS2_A_DY[i],
                                (float)e->dir * 3.0f, 0.0f, 0, atk, 5,
                                9.81f, (int)(e - G.enemies));
                char se[24];
                snprintf(se, sizeof(se), "2boss_spinner_%d", 1 + rand() % 4);
                enemy_se(se);
            }
            if (e->ai_t >= BOSS2_A_LEN[i]) {
                /* State_Boss2_Attack checks SpiderWebFlame after every shot,
                 * not only after the third; a webbed player switches the
                 * boss straight into the hop state. */
                if (G.web_t > 0) {
                    boss2_enter_move(e);
                    break;
                }
                if (e->spawn_cd >= 2) {
                    boss2_enter_wait(e, 150, 1);
                } else {
                    e->spawn_cd++;
                    e->phase = rand() % 3;   /* PlayShotAnime randomises */
                    e->ai_t = 0.0f;
                    e->boss2_shot = 0;
                }
            }
            break;
        }
        if (e->ai_state == BOSS2_WAIT) {
            /* State_Boss2_Wait.OnUpdate decrements first and returns while
             * the count is positive.  Wait(null) therefore decides
             * immediately (Auto -> Attack or Hobaku); Wait(150/120, Jump)
             * counts down and then re-checks SpiderWebFlame. */
            enemy_gravity_g(e, dt, 39.24f);
            e->wait_frames--;
            if (e->wait_frames > 0) break;
            if (e->wait_jump) {
                if (G.web_t > 0) {
                    boss2_enter_move(e);
                } else {
                    boss2_enter_jump(e);
                }
            } else if (enemy_player_search_hit(e)) {
                boss2_enter_near(e);
            } else {
                boss2_enter_attack(e);
            }
            break;
        }
        if (e->ai_state == BOSS2_JUMP) {
            if (e->move_phase == 0) {
                if (e->ai_t >= BOSS2_J_KEY) {
                    enemy_se("2boss_jamp");
                    e->base_y = e->y;
                    e->jump_frames = 0;
                    e->move_phase = 1;
                    e->on_ground = 0;
                    e->vx = e->vy = 0.0f;
                }
                break;
            }
            if (e->move_phase == 1) {    /* transform.DOMove, 0.2 s OutQuad */
                e->jump_frames++;
                if ((float)e->jump_frames >= BOSS2_DOMOVE * 60.0f) {
                    e->jump_frames = 0;
                    float target = (G.facing > 0) ? -1.84f : 1.84f;
                    float nx = G.px + target;
                    if (target < 0.0f) {
                        if (nx < -3.00f) nx = -3.00f;   /* BossJumpPoint_L */
                    } else {
                        if (nx > 3.014f) nx = 3.014f;   /* BossJumpPoint_R */
                    }
                    /* player.localScale.x > 0 -> boss localScale (-1,1,1),
                     * which is dir +1 in the port's art convention. */
                    e->dir = (G.facing > 0) ? 1 : -1;
                    e->x = nx;
                    e->y = 3.24f + foot;                /* jumpPointL.y */
                    e->move_phase = 2;
                } else {
                    float u = (float)e->jump_frames / (BOSS2_DOMOVE * 60.0f);
                    float ease = 1.0f - (1.0f - u) * (1.0f - u);
                    float ty = 3.24f + foot;   /* DOMove target, root y 3.24 */
                    e->y = e->base_y + (ty - e->base_y) * ease;
                }
                break;
            }
            e->ai_state = BOSS2_FALL;
            e->ai_t = 0.0f;
            e->move_phase = 0;
            break;
        }
        if (e->ai_state == BOSS2_FALL) {
            if (e->move_phase == 1) {
                if (e->ai_t >= BOSS2_TYAK_LEN) boss2_enter_wait(e, 0, 0);
                break;
            }
            {
                int was_air = !e->on_ground;
                /* Boss 2's Rigidbody2D gravityScale is 4, not 1. */
                enemy_gravity_g(e, dt, 39.24f);
                if (was_air && e->on_ground) {
                    enemy_se("2boss_landing");
                    e->vx = e->vy = 0.0f;
                    e->move_phase = 1;
                    e->ai_t = 0.0f;
                }
            }
            break;
        }
        if (e->ai_state == BOSS2_NEAR) {
            /* State_Boss2_NearAttack plays "yobi_hobaku"; the boss_2
             * controller then chains the three yobi states into A3, whose
             * shot sprite boss_2 21 is keyed at 0.39 s.  The state spawns
             * Boss2HobakuBullet when the renderer reaches that sprite and
             * leaves to Wait(150, Jump) once A3's normalizedTime reaches 1,
             * i.e. 0.72 + 0.39 = 1.11 s and 0.72 + 1.17 = 1.89 s. */
            enemy_gravity_g(e, dt, 39.24f);
            if (!e->boss2_shot && e->ai_t >= BOSS2_NEAR_SHOT) {
                /* hobakuBulletPoint is (-1.834,+0.449) from the root. */
                spawn_bullet_ex(e->x + (float)e->dir * 1.834f,
                                e->y - foot + 0.449f, 0.0f, 0.0f, 0, atk, 4,
                                0.0f, (int)(e - G.enemies));
                enemy_se("2boss_capture");
                e->boss2_shot = 1;
            }
            if (e->boss2_shot &&
                e->ai_t >= BOSS2_NEAR_SWITCH + BOSS2_A_LEN[2])
                boss2_enter_wait(e, 150, 1);
            break;
        }
        if (e->ai_state == BOSS2_MOVE) {
            /* State_Boss2_Move: hop with AddForce(±100*mass, 400*mass) at
             * gravityScale 2 (0.02 s step => ±2, 8); the force is applied on
             * the J clip's jump-sprite key (0.49 s).  Every landing plays
             * tyakuti and waits 20 frames; the Move hop has no SE. */
            if (e->move_phase == 0) {
                /* OnUpdate snaps the hop scale before it checks the near
                 * flag, so NearAttack inherits the turn. */
                e->dir = (G.px < e->x) ? -1 : 1;
                if (enemy_player_search_hit(e)) {
                    boss2_enter_near(e);
                    e->vx = e->vy = 0.0f;
                    break;
                }
                e->vx = e->vy = 0.0f;
                e->ai_t = 0.0f;
                e->move_phase = 1;
                break;
            }
            if (e->move_phase == 1) {
                /* State_Boss2_Move sets gravityScale 2 before PlayAnime("J") and
                 * keeps the body grounded until the jump-sprite key. */
                enemy_gravity_g(e, dt, 19.62f);
                if (e->ai_t >= BOSS2_J_KEY) {
                    e->vx = (float)e->dir * 2.0f;
                    e->vy = 8.0f;
                    e->on_ground = 0;
                    e->move_phase = 2;
                }
                break;
            }
            if (e->move_phase == 2) {
                enemy_move_x(e, e->vx * dt);
                /* The authored BossWall colliders stop MoveCharaX at the arena
                 * edges.  The port's stage grid does not include those props,
                 * so clamp the boss to the wall inner faces after a hop. */
                if (e->x < -4.84f) e->x = -4.84f;
                if (e->x > 4.372f) e->x = 4.372f;
                {
                    int was_air = !e->on_ground;
                    enemy_gravity_g(e, dt, 19.62f);
                    if (was_air && e->on_ground) {
                        /* Move.OnGroundHit plays tyakuti and sets
                         * _waitFlame = 20 on every landing. */
                        e->vx = 0.0f;
                        e->ai_t = 0.0f;
                        e->move_phase = 3;   /* tyakuti, no landing SE */
                    }
                }
                break;
            }
            if (e->ai_t >= 20.0f / 60.0f) {   /* OnGroundHit WaitFlame=20 */
                e->ai_t = 0.0f;
                e->move_phase = 0;
            }
            break;
        }
        /* Unknown state: fall back to Wait so the boss cannot freeze. */
        boss2_enter_wait(e, 0, 0);
        break;
    }
    case 13: /* EmNiseUdongeView.  GameSceneBase starts Jump immediately on
              * spawn (JumpPower 200 => 4 u/s, JumpAftFlame 60); every landing
              * starts Wait(_jumpAftFlame), then Wait -> Dash(120f at speed 2).
              * At the dash midpoint, if the player was above at dash start, a
              * 50% roll starts Jump(350 => 7 u/s, JumpAftFlame 20).  The
              * PopPoint keeps Body_Hit disabled for the first second. */
        if (e->spawn_cd > 0) e->spawn_cd--;
        if (e->ai_state == 3) {
            /* Jump keeps its entry horizontal velocity and plays Fall while
             * rising; no new animation is played on the way down.  Use the
             * walkway support rule: the pop points sit above raised
             * background ledges, and the 0.55-unit generic probe landed the
             * clone on that art instead of the walkway the player uses. */
            e->x += e->vx * dt;
            enemy_gravity_walkway(e, dt);
            if (e->on_ground) {
                e->move_phase = (e->phase & 8) ? 60 : 20;
                e->phase &= ~8;
                e->ai_state = 2;
                e->ai_t = 0.0f;
                e->vx = 0.0f;
            }
            break;
        }
        if (e->ai_state == 0) {
            if (e->ai_t >= 1.0f) {              /* Wait(60) after a dash */
                e->ai_state = 1;
                e->ai_t = 0.0f;
                e->vx = (G.px > e->x) ? 2.0f : -2.0f;
                e->dir = e->vx > 0 ? 1 : -1;
                e->phase = (G.py > e->y) ? 1 : 0;   /* _plTopFlg */
            }
        } else if (e->ai_state == 2) {
            if (e->ai_t >= (float)e->move_phase / 60.0f) {
                e->ai_state = 1;
                e->ai_t = 0.0f;
                e->vx = (G.px > e->x) ? 2.0f : -2.0f;
                e->dir = e->vx > 0 ? 1 : -1;
                e->phase = (G.py > e->y) ? 1 : 0;
            }
        } else if (e->ai_state == 1) {
            if (e->ai_t >= 1.0f && !(e->phase & 2)) {
                e->phase |= 2;           /* roll the jump chance once */
                if ((e->phase & 1) && (rand() & 1)) {
                    e->ai_state = 3;
                    e->vx = (e->dir > 0) ? 2.0f : -2.0f;
                    e->vy = 7.0f;
                    e->on_ground = 0;
                    break;
                }
            }
            {
                float step = e->dir * 2.0f * dt;
                if (!fake_udonge_step_blocked(e, e->x + step))
                    enemy_move_x(e, step);
            }
            if (e->ai_t >= 2.0f) {              /* Dash(120) */
                e->ai_state = 0;
                e->ai_t = 0.0f;
            }
        }
        enemy_gravity_walkway(e, dt);
        break;
    case 14: /* boss3: 350-frame float, then charge/flash; no bullets */
        if (e->phase == 0) {
            /* State_Boss3_Float: speed 0.5 on each axis toward
             * (player.x +/- 2, tgtY), clamped by the four authored
             * bossMove transforms.  tgtY alternates between the top and
             * bottom at the serialized 0.1-unit thresholds. */
            if (e->move_phase == 0) {
                e->base_y = BOSS3_MOVE_YB;
                e->move_phase = 1;
            }
            float tx = G.px + (G.facing >= 0 ? 2.0f : -2.0f);
            if (tx > BOSS3_MOVE_XR) tx = BOSS3_MOVE_XR;
            if (tx < BOSS3_MOVE_XL) tx = BOSS3_MOVE_XL;
            float dx = tx - e->x;
            float dy = e->base_y - e->y;
            /* State_Boss3_Float normalizes the direction and applies 0.5
             * units/s on each axis, so a diagonal move is 0.707 u/s. */
            float len = sqrtf(dx * dx + dy * dy);
            float step = 0.5f * dt;
            if (len > 0.0001f) {
                dx = dx / len * step;
                dy = dy / len * step;
            } else {
                dx = dy = 0.0f;
            }
            e->x += dx;
            e->y += dy;
            /* State_Boss3_Float writes rb2d.velocity every frame; keep the
             * last value so Attack/Death can apply the authored 0.8 damping. */
            e->vx = dt > 0.0f ? dx / dt : 0.0f;
            e->vy = dt > 0.0f ? dy / dt : 0.0f;
            if (e->y <= BOSS3_MOVE_YB + 0.1f) e->base_y = BOSS3_MOVE_YT;
            if (e->y >= BOSS3_MOVE_YT - 0.1f) e->base_y = BOSS3_MOVE_YB;
            /* State_Boss3_Float plays boss_3_hurimuki whenever the boss is
             * on the wrong side of the player for its current localScale,
             * then flips the scale and returns to float at normalizedTime 1.
             * dir 1 is the authored +scale (native left); -1 is mirrored. */
            /* State_Boss3_Float checks the 350-frame attack clock before the
             * hurimuki turn.  Starting the attack abandons a turn in progress
             * and leaves localScale unchanged. */
            if (e->ai_t >= 350.0f / 60.0f) {
                e->phase = 1;
                e->ai_t = 0;
                e->ai_state = 0;
                e->turn_t = 0.0f;
            } else if (e->turn_t > 0.0f) {
                e->turn_t -= dt;
                if (e->turn_t <= 0.0f) {
                    /* State_Boss3_Float flips localScale unconditionally
                     * when the clip reaches normalizedTime 1.  If the player
                     * crossed during the turn, the next frame starts the
                     * required second hurimuki turn. */
                    e->turn_t = 0.0f;
                    e->dir = -e->dir;
                }
            } else if (e->x > G.px && e->dir < 0) {
                e->turn_t = BOSS3_TURN_LEN;
            } else if (e->x < G.px && e->dir > 0) {
                e->turn_t = BOSS3_TURN_LEN;
            }
        } else {
            /* State_Boss3_Attack: attack_chage runs twice (two chained
             * 0.32 s states), then attack (12 drawings, 1.02 s).
             * attackSprite is "boss_3 43" (attack frame 7); its RedFlash
             * tween runs 0.2 s before the 0.1 s trigger appears. */
            e->vx *= 0.8f;
            e->vy *= 0.8f;
            e->x += e->vx * dt;
            e->y += e->vy * dt;
            if (e->ai_t >= BOSS3_ATTACK_CHAGE && !(e->ai_state & 1)) {
                e->ai_state |= 1;
                enemy_se("3boss_attack");
            }
            if (e->ai_t >= BOSS3_FLASH_TWEEN_AT && !(e->ai_state & 4)) {
                e->ai_state |= 4;
                G.flash_on = 1;
                G.flash_t = 0.0f;
                G.flash_trig = 0.0f;
            }
            if (e->ai_t >= BOSS3_FLASH_AT && !(e->ai_state & 2)) {
                e->ai_state |= 2;
                G.flash_trig = 0.1f;
            }
            if (G.flash_trig > 0.0f) {
                /* RedFlashObject.OnTriggerStay2D runs every physics frame
                 * while the authored 0.1 s trigger is active. */
                if (boss3_flash_hits_player(e) &&
                    !player_in_hypnosis_cover()) {
                    G.saimin_t = 300;
                    G.saimin_presses = 0;
                    G.gauge_key_side = 0;
                }
            }
            if (e->ai_t >= BOSS3_ATTACK_CHAGE + BOSS3_ATTACK_LEN) {
                e->phase = 0;
                e->ai_t = 0;
                e->ai_state = 0;
                e->turn_t = 0.0f;
                /* State_Boss3_Float.OnEnter re-arms at the bottom target. */
                e->base_y = BOSS3_MOVE_YB;
                e->move_phase = 1;
            }
        }
        break;
    case 41: /* boss1 arm: moves across, bobs, despawns after 500 frames */
        if (e->spawn_cd > 0) {
            e->spawn_cd -= (int)(dt * 60.0f);
            e->x += e->dir * 1.0f * dt;
            e->y = e->base_y + sinf(e->anim_t * 2.0f) * 0.5f;
            if (e->spawn_cd <= 0) e->dead = 1;
        }
        break;
    case 4: /* boss1: authored path plus one arm every 400 frames */
        /* boss_1_mouth controller: five 0.48 s loop states, then the 0.56 s
         * attack state.  The AttackShot event is at 0.4 s into the attack.
         * One bomb per 2.96 s controller cycle.  The common update above
         * already advanced ai_t. */
        if (e->ai_t >= 2.96f) {
            e->ai_t -= 2.96f;
            e->ai_state &= ~1;
        }
        if (e->ai_t >= 2.80f && !(e->ai_state & 1)) {
            boss1_shoot_bomb(e, atk);
            e->ai_state |= 1;
        }
        if (e->spawn_cd <= 0) {
            int arms = 0;
            for (int i = 0; i < G.nenemies; i++)
                if (!G.enemies[i].dead && G.enemies[i].id == 41) arms++;
            if (arms < 4) boss1_spawn_arm(e, rand() & 1);
            e->spawn_cd = 400;
        } else {
            e->spawn_cd -= (int)(dt * 60.0f);
        }
        if (G.stage_index >= 3) {
            /* Stage1Boss moves the boss along its authored 40 s route, not
             * toward the player. */
            G.boss_path_t += dt;
            float bx, by;
            boss1_path_pos(G.boss_path_t, &bx, &by);
            e->x = bx;
            e->y = by;
            e->vx = e->vy = 0.0f;
            e->on_ground = 1;
        } else {
            enemy_move_x(e, (G.px < e->x ? -1.0f : 1.0f) * 0.7f * dt);
        }
        break;
    default:
        e->dir = (G.px < e->x) ? -1 : 1;
        enemy_move_x(e, e->dir * 1.0f * dt);
        enemy_gravity(e, dt);
        break;
    }

    /* contact damage / down handling.  Recompute after AI movement so the
     * Body_Hit collider is at this frame's transform, as OnTriggerStay2D is. */
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    int touching = !G.h_active && enemy_body_contact_on(e) &&
                   enemy_body_enabled(e) &&
                   enemy_body_hits_box(e, pcx, pcy, phw, phh);
    if (touching) {
        if (G.down) {
            /* One shared downed-hit resolver: world captors start FuckStart,
             * fake Udonge captures while saimin is live, and everything else
             * (including RedSlime's body) sets FunbariFlame. */
            player_damage(atk, e->x, e->gameover,
                          (int)(e - G.enemies), 1);
            return;
        } else if (id == 10) {
            /* WhiteMon is a grab enemy: contact starts its H even at full HP.
             * State_WhiteMon_Fuck calls FuckStart with the authored
             * CameraPostion (7.28, 5.143) and GagePositon (8.687, 5.55), so
             * this is a world capture, not the full-screen GameOver stream.
             * GameSceneBase calls EnemyHitPrecenter first (damage + Dmg) and
             * then WhiteMon's OnPlayerDmage hook (FuckStart). */
            /* GameSceneBase.OnEnemyHitStay calls Apply() and then always
             * StateMachine.OnPlayerDmage().  WhiteMon's Stand/Shot hook
             * starts Fuck unconditionally, so contact grabs even during
             * Damage/Muteki/Saimin; only the damage itself is gated. */
            if (G.invuln <= 0 && G.damage_t <= 0 && G.saimin_t <= 0) {
                G.hp -= atk;
                if (G.hp < 0) G.hp = 0;
                audio_play_se("Dmg");
                /* EnemyHitPrecenter starts State_Pl_Damage before WhiteMon's
                 * OnPlayerDmage hook starts Fuck, so the retained Fuck pose
                 * is Hirumi_1/Hirumi_2. */
                G.pstate = PS_DAMAGE;
                G.pstate_t = 0.0f;
                G.damage_anim = rand() & 1;
            }
            start_world_capture((int)(e - G.enemies));
        } else if (id == 9) {
            /* EmRedSlime's body contact only starts State_RedSlime_Attack;
             * its authored RedSlimeBullet is the damage/capture source. */
        } else if (id == 13 && G.saimin_t > 0 && e->ai_state == 1) {
            /* The stage-3 kill chain: flash freezes, then this exact clone
             * starts Fuck from State_NUdonge_Dash.OnPlayerToDamage.  Wait,
             * Jump and Land have no capture hook in the PC. */
            start_fake_h((int)(e - G.enemies), 1);
        } else if (!G.h_active) {
            player_damage(atk, e->x, e->gameover,
                          (int)(e - G.enemies), 1);
        }
    }
    /* Body_Hit_Jump: polygon bounds x=-0.612..0.453, y=-0.026..1.146 in the
     * prefab, converted like Body_Hit (+0.102 x, -0.766 y).  It is enabled
     * for the same ten frames while Body_Hit is off and is a damaging hit,
     * not a capture shape. */
    if (!G.h_active && !G.down && id == 2 && e->ai_state == 1 &&
        !e->on_ground && e->jump_frames >= 1 && e->jump_frames <= 10 &&
        G.invuln <= 0 && G.damage_t <= 0) {
        float jcx = e->x + 0.022f * (float)e->dir;
        float jcy = e->y - 0.206f;
        if (overlaps(pcx, pcy, phw, phh, jcx, jcy, 0.532f, 0.586f))
            player_damage(atk, e->x, e->gameover,
                          (int)(e - G.enemies), 1);
    }
}

static int prop_touches_player(const Prop *p, float w, float h, float dy)
{
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    return fabsf(pcx - p->x) < w * 0.5f + phw &&
           fabsf(pcy - (p->y + dy)) < h * 0.5f + phh;
}

static int player_in_hypnosis_cover(void)
{
    if (!G.loaded) return 0;
    /* PC FlashGuadObject tests PlayerCollect.View.bodyCorePoint.  The player
     * prefab authors it at local (-0.007, 0.558); the port's G.py is the
     * body centre, 0.42 above the same feet pivot. */
    return pack_point_in_cover(&G.stage, G.px - 0.007f, G.py + 0.138f);
}

/* RedFlashObject.OnTriggerStay2D sets RedSaiminFlg only while the player's
 * collider overlaps Boss3View.RedFlashObject.  The polygon is a child of the
 * boss root and mirrors with localScale.x, so test the player body box against
 * the authored hull in the boss's local space. */
static int boss3_flash_hits_player(const Enemy *e)
{
    float pcx, pcy, phw, phh;
    player_body_box(&pcx, &pcy, &phw, &phh);
    float bx = pcx;
    if (e->dir < 0) bx = 2.0f * e->x - pcx;
    EnemyPoly flash = { BOSS3_FLASH_POLY, 20 };
    return poly_overlaps_box(e->x, e->y, flash, bx, pcy, phw, phh);
}

/* Stage3_UdongePopPoint's authored PopUp interval is 360 frames in Stage 3
 * and 420 in Boss 3.  The owner asked to halve only the final boss fight. */
static int fake_popup_interval_frames(void)
{
    return (G.stage_index == 5) ? 210 : 360;
}

static void update_props(float dt, int only_fake_boss)
{
    for (int i = 0; i < G.nprops; i++) {
        Prop *p = &G.props[i];
        if (!p->active) continue;
        if (only_fake_boss && p->type != 9) continue;
        /* Type 5 owns t as its pop/cooldown countdown; incrementing it here
         * cancelled the per-frame decrement below. */
        if (p->type != 5) p->t += dt;
        float dx = fabsf(G.px - p->x), dy = fabsf(G.py - p->y);
        if (p->type == 3 && prop_touches_player(p, 0.3576f, 0.3338f, 0.006f)) {
            /* ItemHpRecoverView: Hp += floor(MaxHp / 3), not capped.  The
             * authored RecoveryEffect is instantiated at the item before it
             * is destroyed, together with Audio/SE/HPRec. */
            G.hp += G.maxhp / 3;
            effect_burst(p->x, p->y, EFFECT_RECOVERY);
            effect_burst(p->x, p->y, EFFECT_RECOVERY_STAR);
            effect_burst(p->x, p->y, EFFECT_RECOVERY_FLICK);
            effect_burst(p->x, p->y, EFFECT_RECOVERY_GLOW);
            p->active = 0;
            enemy_se("HPRec");
        } else if (p->type == 5) {
            /* Stage3Boss.In hides udongePointObj until the 1 s fly-in ends;
             * BossEndEffect hides it again at death.  Gate the pop points to
             * the live fight so no clone can spawn before the entrance or
             * after the boss is released. */
            if (G.stage_index == 5 && G.boss_state != 2) continue;
            /* Stage3_UdongePopPoint: first overlap arms a 10-frame delay.
             * The point then spawns one clone; after that clone dies it waits
             * 300 frames and can spawn another.  It never deactivates. */
            /* Stage3_UdongePopPoint/PlayerSeach_Hit is 9.63 x 5.66. */
            float hw = p->w > 0.01f ? p->w * 0.5f : 4.815f;
            float hh = p->h > 0.01f ? p->h * 0.5f : 2.83f;
            float pcx, pcy, phw, phh;
            player_body_box(&pcx, &pcy, &phw, &phh);
            int in_trigger = fabsf(pcx - p->tx) < hw + phw &&
                             fabsf(pcy - p->y) < hh + phh;
            if (p->phase == 0) {
                if (in_trigger) { p->phase = 1; p->t = 10.0f / 60.0f; }
            } else if (p->phase == 1) {
                p->t -= dt;
                if (p->t <= 0.0f) {
                    Enemy *e = spawn_enemy_at(13, p->x, p->y);
                    if (e) {
                        p->phase = 2;
                        p->target_enemy = (int)(e - G.enemies);
                        int slot = G.pop_i;
                        /* Stage3_UdongePopPoint plays its child ParticleSystems
                         * at the pop point itself (local 0,0), not at the
                         * clone's floor-corrected feet. */
                        G.pop_x[slot] = p->x;
                        G.pop_y[slot] = p->y;
                        G.pop_t[slot] = 0.50f;
                        G.pop_i = (G.pop_i + 1) % POP_EFFECT_SLOTS;
                        enemy_se("NISEudonge_advent");
                    } else {
                        p->phase = 0;
                    }
                }
            } else if (p->phase == 2) {
                Enemy *e = (p->target_enemy >= 0 &&
                            p->target_enemy < G.nenemies)
                               ? &G.enemies[p->target_enemy] : NULL;
                if (!e || e->dead || !e->active || e->id != 13) {
                    p->phase = 3;
                    p->t = (float)fake_popup_interval_frames() / 60.0f;
                }
            } else if (p->phase == 3) {
                p->t -= dt;
                /* PC latches _popUpFlg on the first trigger stay and keeps
                 * producing clones after 150 frames even if the player left. */
                if (p->t <= 0.0f) p->phase = 1;
            }
        } else if (p->type == 7) {
            /* RedFlashObject is an invisible 9.76x5.47 trigger parented to
             * Main Camera, so it is the whole screen, not a world box at the
             * editor camera position.  Stage3BossGimmick enables it for 0.1 s
             * when attack_oku releases the hypnosis. */
            p->x = G.camx;
            p->y = G.camy;
        } else if (p->type == 9) {
            /* Stage3BossGimmick.  Serialized overrides: flashFlame=300,
             * speed=50, maxSpeed=720.  Boss2FlashPoint is a child of Main
             * Camera at local (1.83,0.74), so its world point is the camera
             * centre plus that offset.  Treating the local pair as world
             * sent the fake boss flying to x=1.83 (away from the opening)
             * instead of hovering at the right of the framed view.  After the
             * 5 s countdown it plays chage_kaisi, then holds boss_3_chage
             * until NowAnimeTime() reaches 6 (six seconds of looped state
             * time), then attack_oku.  The red flash starts 0.2 s into
             * attack_oku and stays active for 0.1 s. */
            const float tx = G.camx + 1.83f, ty = G.camy + 0.74f;
            const float speed = 50.0f;
            float ddx = tx - p->x, ddy = ty - p->y;
            float dist = sqrtf(ddx * ddx + ddy * ddy);
            if (dist > 0.001f) {
                float step = speed * dt;
                if (step > dist) step = dist;
                p->x += ddx / dist * step;
                p->y += ddy / dist * step;
            }
            /* Initial localScale.x is +0.75 (native sprite faces left).  A
             * movement direction opposite that scale plays hurimuki until
             * its normalized time passes 1; the 0.5 s clip loops twice, so
             * the flip happens after 1.0 s. */
            if (p->phase == 0) {
                int desired = ddx < 0.0f ? 1 : -1;
                if (p->turn_t > 0.0f) {
                    p->turn_t -= dt;
                    /* Stage3BossGimmick flips localScale unconditionally
                     * when the hurimuki state passes normalizedTime 1. */
                    if (p->turn_t <= 0.0f) p->facing = -p->facing;
                } else if (desired != p->facing) {
                    p->turn_t = BOSS3_TURN_LEN;
                }
            }
            if (p->phase == 0) {
                G.redflash_pulse = 0.0f;
                p->phase_t += dt;
                if (p->phase_t >= 300.0f / 60.0f) {
                    p->phase = 1;
                    p->phase_t = 0.0f;
                    p->turn_t = 0.0f;
                    G.redflash_pulse = 0.0f;
                    enemy_se("3boss_Back_Attackchage");
                }
            } else if (p->phase == 1) {
                p->phase_t += dt;
                float t = p->phase_t - BOSS3_CHAGE_KAISI_DUR;
                /* Stage3BossGimmick checks boss_3_chage's normalized time
                 * each frame: < 0.1 starts the 0 -> 0.15 DOTween, > 0.9
                 * clears _yobiFlash for the next loop.  With 13 drawings at
                 * 16.667 fps that is one pulse at the start of each loop. */
                if (t >= 0.0f) {
                    float cycle = fmodf(t, BOSS3_CHAGE_DUR);
                    /* Stage3BossGimmick's DOTween ramps 0 -> 0.15 over
                     * 0.2 s, then 0.15 -> 0 over the next 0.2 s. */
                    if (cycle < 0.2f)
                        G.redflash_pulse = BOSS3_CHAGE_PULSE * (cycle / 0.2f);
                    else if (cycle < 0.4f)
                        G.redflash_pulse = BOSS3_CHAGE_PULSE *
                                           (1.0f - (cycle - 0.2f) / 0.2f);
                    else
                        G.redflash_pulse = 0.0f;
                } else {
                    G.redflash_pulse = 0.0f;
                }
                if (t >= BOSS3_CHAGE_ATTACK_TIME) {
                    p->phase = 2;
                    p->phase_t = 0.0f;
                    p->hp = 0;
                    G.redflash_pulse = 0.0f;
                    G.fake_flash_on = 1;
                    G.fake_flash_t = 0.0f;
                    G.fake_flash_trig = 0.0f;
                    enemy_se("3boss_Back_Attack");
                }
            } else {
                G.redflash_pulse = 0.0f;
                p->phase_t += dt;
                if (p->phase_t >= 0.2f && !(p->hp & 1)) {
                    p->hp |= 1;
                    G.fake_flash_trig = 0.1f;
                    for (int j = 0; j < G.nprops; j++)
                        if (G.props[j].type == 7) G.props[j].active = 1;
                }
                if (G.fake_flash_trig > 0.0f) {
                    /* RedFlashObject spans 9.76x5.47 and follows Main Camera.
                     * OnTriggerStay2D checks every physics frame while the
                     * authored 0.1 s trigger is active. */
                    for (int j = 0; j < G.nprops; j++) {
                        Prop *r = &G.props[j];
                        if (r->type != 7) continue;
                        float rcx, rcy, rhw, rhh;
                        player_body_box(&rcx, &rcy, &rhw, &rhh);
                        r->x = G.camx;
                        r->y = G.camy;
                        int in_flash = fabsf(rcx - r->x) <
                                           (r->w > 0.01f ? r->w * 0.5f : 4.88f) + rhw &&
                                       fabsf(rcy - r->y) <
                                           (r->h > 0.01f ? r->h * 0.5f : 2.735f) + rhh;
                        if (in_flash && !player_in_hypnosis_cover()) {
                            G.saimin_t = 300;
                            G.saimin_presses = 0;
                            G.gauge_key_side = 0;
                        }
                    }
                }
                if (p->phase_t >= 0.3f) {
                    for (int j = 0; j < G.nprops; j++)
                        if (G.props[j].type == 7) G.props[j].active = 0;
                }
                if (p->phase_t >= BOSS3_ATTACK_OKU_LEN) {
                    /* The controller's attack_oku -> float transition has no
                     * exit duration, so the float clip restarts at 0. */
                    p->phase = 0;
                    p->phase_t = 0.0f;
                    p->hp = 0;
                    p->t = 0.0f;
                }
            }
        } else if (p->type == 6) {
            /* PC level5 SavePoint trigger boxes:
             *   セーブポイント     x 50.313..51.024  y -12.355..-11.539
             *   セーブポイント (1) x 77.303..78.014  y  -3.725..-2.909
             * Both are 0.711 x 0.816 and their centre is 0.017 below the
             * flag sprite centre.  The old trigger centre was 0.017 below
             * the flag base, 0.44-0.50 lower than the PC box.  The respawn
             * anchor stays on p->y. */
            float save_w = 0.7103f, save_h = 0.8153f, save_dy = -0.017f;
            if (G.stage_index == 1) {
                save_w = 0.711f;
                save_h = 0.816f;
                save_dy = p->draw_y + SAVE_FLAG_HALF_H - 0.017f - p->y;
            }
            if (prop_touches_player(p, save_w, save_h, save_dy)) {
                G.spawn_x = p->x;
                G.spawn_y = p->y + PL_HH;  /* checkpoint_y is G.py, body centre */
                G.checkpoint_stage = G.stage_index;
                G.checkpoint_x = p->x;
                G.checkpoint_y = p->y + PL_HH;
                G.checkpoint_valid = 1;
                p->active = 0;
                /* SavePointView instantiates its authored blue effectParticle
                 * at its own transform, not at the flag sprite centre.  The
                 * scene SavePoint root is (67.775,6.2617) and the flag base is
                 * 5.365, so the effect anchor is +0.8967 above p->y. */
                effect_burst(p->x, p->y + 0.8967f, EFFECT_SAVE);
                effect_burst(p->x, p->y + 0.8967f, EFFECT_SAVE_STAR);
                effect_burst(p->x, p->y + 0.8967f, EFFECT_SAVE_GLOW);
                enemy_se("ItemGet");
            }
        }
    }
}

/* PC Stage3BossGimmick.Update has no player-state guard.  Keep its chage
 * clock and 0.15 red pulse running while down/get-up/damage/saimin freeze the
 * player and the other props. */
static void update_fake_boss_only(float dt)
{
    update_props(dt, 1);
}

static void update_saimin(const Input *in, float dt)
{
    G.pvx = 0;
    /* SaiminFlame freezes input, not gravity.  A player hypnotized in midair
     * must fall and land instead of hanging in the air. */
    G.pvy -= GRAVITY * dt;
    if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
    update_player_physics(dt);
    if (G.on_ground && G.pstate != PS_STAND) {
        G.pstate = PS_STAND;
        G.pstate_t = 0.0f;
    }
    if (in->left && !G.prev_left) { G.saimin_presses++; G.gauge_key_side = 1; }
    if (in->right && !G.prev_right) { G.saimin_presses++; G.gauge_key_side = 2; }
    G.prev_left = in->left;
    G.prev_right = in->right;
    if (G.saimin_presses >= 20) {
        G.saimin_t = 0;
        G.saimin_presses = 0;
        G.gauge_key_side = 0;

        return;
    }
    G.saimin_t--;
    if (G.saimin_t > 0) {
        /* The player is frozen, but the enemies and their bullets still act. */
        for (int i = 0; i < G.nenemies; i++) {
            if (G.enemies[i].dead) continue;
            update_enemy(&G.enemies[i], dt);
            if (G.state != ST_PLAY) return;
        }
        update_bullets(dt);
        if (G.state != ST_PLAY) return;
        return;
    }
    /* SaiminFlame has run out.  State_NUdonge_Dash only grabs while
     * SaiminFlame > 0, so an expired timer must not force a capture just
     * because a clone is nearby; that was the infinite re-capture loop. */
    G.saimin_t = 0;
}

static void end_h_rescue(void)
{
    G.fake_h_cam = 0;
    if (G.hfake_loaded) {
        pack_stream_close(&G.hfake);
        G.hfake_loaded = 0;
    }
    if (G.h_world == 2) {
        /* State_NUdonge_Fuck.OnExit resets NUdongeFuckCnt.  The rescue also
         * ends the hypnosis, so another clone cannot immediately re-grab. */
        G.fake_h_count = 0;
        G.saimin_t = 0;
        G.saimin_presses = 0;
        G.gauge_key_side = 0;
        /* State_NUdonge_Fuck.OnExit starts Wait(60).  The clone's own 1 s
         * wait is the PC recovery; no extra lock is used. */
        G.capture_lock_t = 0.0f;
        G.h_fake_mode = 0;
        G.h_fake_stage = 0;
        /* State_NUdonge_Fuck.OnExit starts Wait(60).  The Jump belongs to
         * State_NUdonge_NearFuck.OnUpdate, not to the Fuck exit. */
        for (int i = 0; i < G.nenemies; i++) {
            Enemy *o = &G.enemies[i];
            if (o->id == 13 && o->ai_state == 4 && !o->dead) {
                o->ai_state = 0;
                o->ai_t = 0.0f;
                o->wait_frames = 60;
                o->vy = 0.0f;
                o->on_ground = 1;
                o->phase |= 8;
            }
        }
    }
    if (G.h_world) {
        Enemy *e = (G.h_enemy >= 0 && G.h_enemy < G.nenemies) ?
                   &G.enemies[G.h_enemy] : NULL;
        if (e) {
            if (e->id == 12) {
                /* State_Boss2_Hobaku.OnEndFuckMode starts Wait with
                 * NextTurn.Jump and WaitFlame=120. */
                boss2_enter_wait(e, 120, 1);
            } else {
                e->ai_state = 0;   /* State_Enemy*_Stand */
                e->ai_t = 0.0f;
            }
            e->anim_t = 0.0f;
        }
        /* FuckEndAction: velocity.x = 5 * -enemy.localScale.x.  The
         * packed actor's localScale.x is e->dir, so this is -e->dir * 5. */
        G.pvx = e ? (float)-e->dir * 5.0f : -5.0f;
        G.pvy = 5.0f;
        /* GamePhase's escape branch clears SaiminFlame for every capture,
         * including a world captor grabbed while the player was hypnotized.
         * Leaving it live let the next fake-Udonge Dash re-grab on the first
         * playable frame, which is the reported endless capture loop. */
        G.saimin_t = 0;
        G.saimin_presses = 0;
        G.h_world = 0;
        G.h_active = 0;
        G.h_enemy = -1;
        G.state = ST_PLAY;
        /* FuckEndAction only raises HP to 1 when the grab itself brought her
         * to zero.  WhiteMon can grab at full HP; escaping must not heal her
         * down to 1. */
        if (G.hp <= 0) G.hp = 1;
        G.invuln = 120;
        G.damage_t = 60;
        G.damage_anim = rand() & 1;
        G.pstate = PS_DAMAGE;
        G.pstate_t = 0.0f;
        G.on_ground = 0;
        G.gauge_key_side = 0;
        G.prev_left = G.prev_right = 0;
        G.h_t = 0.0f;
        G.h_break = 0;
        G.h_phase = 0;
        G.down_need += escape_press_need(10);
        /* FuckEndAction enters State_Pl_Damage, whose OnEnter plays Dmg.
         * Jamp_01 belongs to the down/jump rescue path, not this one. */
        audio_play_se("Dmg");
        set_toast("");
        return;
    }
    if (G.h_loaded) { pack_stream_close(&G.hstage); G.h_loaded = 0; }
    /* No effect-sheet release here: entering the capture already unloaded the
     * stage textures, so the pool has room for the re-upload (98 MiB free on
     * hardware) and keeping the sheets avoids a second ~1 s reload. */
    unsigned int t_reload = sceKernelGetProcessTimeLow();
    if (G.loaded && !pack_stage_gl_reload(&G.stage)) {
        /* A failed partial upload has already been cleared.  Rebuild the
         * stage from its pack so an escape can never leave a black world. */
        load_stage(G.stage_index);
    }
    npc_diag("h return: stage re-upload %u ms, ntex=%d",
             (sceKernelGetProcessTimeLow() - t_reload) / 1000, G.stage.ntex);
    /* H entry freed the native monster banks; restore them before the world
     * resumes so every enemy keeps its authored art after an escape. */
    if (G.loaded) preload_stage_npcs();
    G.h_last_tex = 0;
    G.h_last_w = G.h_last_h = 0;
    G.h_active = 0;
    /* load_stage() above puts up the missing-data screen when the rebuild
     * fails; do not drop into a world that is not there. */
    if (G.state == ST_NO_DATA) return;
    G.state = ST_PLAY;
    /* FuckEndAction only raises HP to 1 when the grab itself brought her to
     * zero; a full-HP grab keeps its current HP. */
    if (G.hp <= 0) G.hp = 1;
    G.invuln = 120;
    /* PC FuckEndAction: DamageFlame 60, MutekiFlame 120, then the player is
     * thrown away from the captor with velocity (+-5, 5) in State_Pl_Damage. */
    G.damage_t = 60;
    G.damage_anim = rand() & 1;
    G.pstate = PS_DAMAGE;
    G.pstate_t = 0;
    G.pvx = (G.h_captor_x < G.px) ? 5.0f :
            (G.h_captor_x > G.px) ? -5.0f :
            (G.facing > 0 ? -5.0f : 5.0f);
    G.pvy = 5.0f;
    G.on_ground = 0;
    G.gauge_key_side = 0;
    G.h_t = 0;
    G.down_need += escape_press_need(10);
    /* FuckEndAction enters State_Pl_Damage, whose OnEnter plays Dmg. */
    audio_play_se("Dmg");
    set_toast("");
    /* The escape re-uploaded the stage's textures (pack_stage_gl_reload), so
     * returning to play is a load too: pay the first-draw cost here, on the
     * capture's last frame, instead of on the first playable one. */
    stage_warmup_present();
}

/* State_Pl_RedSlime_Face escape.  The in-world engulf keeps the stage
 * resident, so unlike end_h_rescue this only drops the red_H player sheets
 * and returns straight to play.  GamePhase's shared gauge code raises HP to 1
 * if needed, sets MutekiFlame=120 and enters State_Pl_Damage; PlayerJumpPre
 * gives the damage state a 6 u/s upward launch.  RedSlimeBullet's
 * FuckEndAction starts the same State_Pl_Damage, so there is no horizontal
 * throw. */
static void end_red_slime_face_escape(void)
{
    release_red_h_player_art();
    G.h_world = 0;
    G.h_active = 0;
    G.h_enemy = -1;
    G.h_enemy_id = 0;
    G.state = ST_PLAY;
    if (G.hp <= 0) G.hp = 1;
    G.invuln = 120;
    G.damage_t = 60;
    G.damage_anim = rand() & 1;
    G.pstate = PS_DAMAGE;
    G.pstate_t = 0.0f;
    G.pvx = 0.0f;
    G.pvy = JUMP_VEL;
    G.on_ground = 0;
    G.gauge_key_side = 0;
    G.prev_left = G.prev_right = 0;
    G.h_t = 0.0f;
    G.h_break = 0;
    G.h_phase = 0;
    G.h_presses = 0;
    /* State_Pl_RedSlime_Face.OnExit calls RedSlimeMoveStartAction once; the
     * shared gauge completion calls it again after starting Damage. */
    G.down_need += escape_press_need(10) * 2;
    audio_play_se("Dmg");
    set_toast("");
}

/* PC per-enemy Fuck animator speed.  At frame 300 every capturable enemy
 * switches to 2x; at frame 450 tentacle/frog reset to 1x, slime drops to
 * 0.5x, and spider stays at 2x while GameOverCngFlg runs. */
static float capture_anim_speed(void)
{
    /* State_Boss2_Hobaku never changes animator.speed. */
    if (G.h_enemy_id == 12) return 1.0f;
    if (G.h_phase >= 2) {
        /* Frame 950: State_WhiteMon_Fuck restores animator.speed = 1, but
         * State_Spider_Fuck only swaps to sex2 and never resets the 2x it set
         * at frame 300. */
        return G.h_enemy_id == 11 ? 2.0f : 1.0f;
    }
    if (G.h_break) {
        const CaptureProfile *p = capture_profile(G.h_enemy_id);
        return p ? p->speed_break : 1.0f;
    }
    return G.h_t >= 300.0f / 60.0f ? 2.0f : 1.0f;
}

/* GamePhase's _fuckingFlame reaches 1,200 750 frames after the break.  It
 * does not count State_Pl_Down frames before FuckStart, so the delay is the
 * full 12.5 s and the complete capture is 20 s from FuckStart. */
static float normal_capture_fail_delay(float after_break)
{
    return after_break > 0.0f ? after_break : 0.0f;
}

/* EnemyView.GutyuSePlay picks a random Kutyu_1..Kutyu_8, or Kutyu_0 when
 * the random bucket is 8.  SyaseiSePlay is always Syasei_0. */
static void capture_gutyu_se(void)
{
    int n = rand() % 9;
    char se[24];
    snprintf(se, sizeof(se), "Kutyu_%d", n == 8 ? 0 : n + 1);
    enemy_se(se);
}

/* AnimationEvents extracted from the authored clips.  h_anim_t already
 * carries the animator speed, so crossing these clip times reproduces the
 * PC GutyuSePlay/SyaseiSePlay calls instead of a fixed cadence.
 *   tentacle_loop .0833/.400; tentacle_orgasm_1 .0833/1.010
 *   frog_sex_loop .0667/.280; frog_ejaculation .500/1.700
 *   Slime_Blue_H_loop .100/.400
 *   spider_sex1 .0167/.320; spider_sex2 .1167/.200;
 *     spider_syasei1 .0833/.720
 *   WhiteMon_Fuck .3167 and .7833 in a 1.200 s loop
 */
static void capture_audio_events(float prev, float now, int phase)
{
    float len, evts[2];
    int nev = 1, syasei = 0;
    if (G.h_enemy_id == 10) {
        len = 1.200f; evts[0] = 0.3166667f; evts[1] = 0.7833333f;
        nev = 2;
    } else if (G.h_enemy_id == 12) {
        if (phase == 1) { len = 0.580f; evts[0] = 0.1333333f; syasei = 1; }
        else {
            /* boss_2_h_success runs 0.31 s, then h_H loops; its event is
             * 0.0167 s into each 0.35 s loop. */
            len = 0.350f; evts[0] = 0.3266667f;
        }
    } else if (G.h_enemy_id == 11) {
        if (phase == 1) { len = 0.720f; evts[0] = 0.0833333f; syasei = 1; }
        else if (phase == 2) { len = 0.200f; evts[0] = 0.1166667f; }
        else { len = 0.320f; evts[0] = 0.0166667f; }
    } else if (phase != 1) {
        /* Pre-break loop, and the frame-950 reset back to the same loop. */
        if (G.h_enemy_id == 2) { len = 0.280f; evts[0] = 0.0666667f; }
        else if (G.h_enemy_id == 3) { len = 0.400f; evts[0] = 0.100f; }
        else { len = 0.400f; evts[0] = 0.0833333f; }
    } else if (G.h_enemy_id == 2) {
        len = 1.700f; evts[0] = 0.500f; syasei = 1;
    } else if (G.h_enemy_id == 3) {
        len = 0.400f; evts[0] = 0.100f;
    } else {
        len = 1.010f; evts[0] = 0.0833333f; syasei = 1;
    }
    if (now <= prev || len <= 0.0001f) return;
    int n0 = (int)floorf(prev / len) - 2;
    int n1 = (int)floorf(now / len) + 2;
    for (int n = n0; n <= n1; n++) {
        for (int j = 0; j < nev; j++) {
            float t = evts[j] + (float)n * len;
            if (t > prev + 0.0001f && t <= now + 0.0001f) {
                if (syasei) enemy_se(G.h_enemy_id == 12 ?
                                    "2boss_ejaculation" : "Syasei_0");
                else if (G.h_enemy_id == 12) enemy_se("2boss_piston");
                else capture_gutyu_se();
            }
        }
    }
}

/* Authored H clips.  State_NUdonge_Fuck never plays H*_2/_3; those are
 * gallery-only drawings.  stage 0=base loop, 1=H1_1, 2=the 450 break. */
static float fake_h_clip_len(int mode, int stage)
{
    if (stage == 2) {
        if (mode == 1) return 0.810f;   /* H1_2: 9 f @ 11.111 */
        if (mode == 2) return 0.720f;   /* H2_1: 8 f */
        return 0.900f;                  /* H3_1/H4_1/H5_1/H6_1: 10 f */
    }
    if (stage == 1) return 0.360f;      /* H1_1: 4 f */
    switch (mode) {
    case 1: return 0.360f;              /* H1: 4 f */
    case 2: return 0.360f;              /* H2: 4 f */
    case 3: return 0.720f;              /* H3: 8 f */
    case 4: return 0.360f;              /* H4: 4 f */
    case 5: return 0.360f;              /* H5: 4 f */
    case 6: return 0.450f;              /* H6: 5 f */
    default: return 0.360f;
    }
}

static const char *fake_h_clip_name(int mode, int stage)
{
    static char buf[48];
    const char *name;
    if (stage == 2) {
        switch (mode) {
        case 1: name = "udonge_enemy_H1_2"; break;
        case 2: name = "udonge_enemy_H2_1"; break;
        case 3: name = "udonge_enemy_H3_1"; break;
        case 4: name = "udonge_enemy_H4_1"; break;
        case 5: name = "udonge_enemy_H5_1"; break;
        default: name = "udonge_enemy_H6_1"; break;
        }
    } else if (stage == 1) {
        name = "udonge_enemy_H1_1";
    } else {
        switch (mode) {
        case 1: name = "udonge_enemy_H1"; break;
        case 2: name = "udonge_enemy_H2"; break;
        case 3: name = "udonge_enemy_H3"; break;
        case 4: name = "udonge_enemy_H4"; break;
        case 5: name = "udonge_enemy_H5"; break;
        default: name = "udonge_enemy_H6"; break;
        }
    }
    snprintf(buf, sizeof(buf), "e13/%s", name);
    return buf;
}

/* AnimationEvents in the authored fake-Udonge H clips. */
static void fake_h_audio(float prev, float now, int mode, int stage)
{
    float len = fake_h_clip_len(mode, stage);
    float evts[2];
    int nev = 1, syasei = 0;
    if (stage == 2) {
        syasei = 1;
        switch (mode) {
        case 1: evts[0] = 0.117f; break;
        case 2: evts[0] = 0.100f; break;
        case 3: evts[0] = 0.200f; break;
        case 4: evts[0] = 0.100f; break;
        case 5: evts[0] = 0.350f; break;
        default: evts[0] = 0.333f; break;
        }
    } else if (stage == 1) {
        evts[0] = 0.100f;
    } else {
        switch (mode) {
        case 1: evts[0] = 0.100f; break;
        case 2: evts[0] = 0.100f; break;
        case 3: evts[0] = 0.117f; evts[1] = 0.467f; nev = 2; break;
        case 4: evts[0] = 0.100f; break;
        case 5: evts[0] = 0.100f; break;
        default: evts[0] = 0.100f; break;
        }
    }
    if (now <= prev || len <= 0.0001f) return;
    int n0 = (int)floorf(prev / len) - 2;
    int n1 = (int)floorf(now / len) + 2;
    for (int n = n0; n <= n1; n++) {
        for (int j = 0; j < nev; j++) {
            float t = evts[j] + (float)n * len;
            if (t > prev + 0.0001f && t <= now + 0.0001f) {
                if (syasei) enemy_se("Syasei_0");
                else capture_gutyu_se();
            }
        }
    }
}

static void update_fake_h(const Input *in, float dt)
{
    G.h_t += dt;
    G.h_zoom_t += dt;
    Enemy *e = (G.h_enemy >= 0 && G.h_enemy < G.nenemies) ?
               &G.enemies[G.h_enemy] : NULL;
    if (!e || e->dead) {
        if (G.hfake_loaded) { pack_stream_close(&G.hfake); G.hfake_loaded = 0; }
        G.h_active = 0;
        G.h_world = 0;
        G.state = ST_PLAY;
        return;
    }

    if (!G.h_break) {
        /* H1 switches to H1_1 at frame 300; every other mode keeps its clip
         * and sets animator.speed=2. */
        if (G.h_fake_mode == 1 && G.h_fake_stage == 0 &&
            G.h_t >= 300.0f / 60.0f) {
            G.h_fake_stage = 1;
            G.h_anim_t = 0.0f;
        }
        /* A second clone in State_NUdonge_Dash close to the pinned player
         * starts NearFuck: NUdongeFuckCnt=2 and this state restarts as H5/H3
         * with another 100 saimin frames. */
        if (G.fake_h_count == 1 &&
            (G.h_fake_mode == 2 || G.h_fake_mode == 4 ||
             G.h_fake_mode == 6)) {
            for (int i = 0; i < G.nenemies; i++) {
                Enemy *o = &G.enemies[i];
                if (i == G.h_enemy || o->dead || !o->active) continue;
                if (o->id != 13 || o->ai_state != 1) continue;
                {
                    float ndx = o->x - G.px, ndy = o->y - G.py;
                    if (ndx * ndx + ndy * ndy >= 1.0f) continue;
                }
                G.fake_h_count = 2;
                G.h_fake_mode = (rand() & 1) ? 5 : 3;
                G.h_fake_stage = 0;
                G.h_anim_t = 0.0f;
                G.h_t = 0.0f;   /* OnEnter resets _fuckCounter */
                if (G.saimin_t > 0) G.saimin_t += 100;
                /* State_NUdonge_NearFuck clears the clone's SpriteRenderer
                 * while Udonge is still pinned; ai_state 4 is that hidden
                 * wait, skipped by draw_enemies. */
                o->ai_state = 4;
                o->anim_t = 0.0f;
                break;
            }
        }
        float prev = G.h_anim_t;
        float speed = (G.h_fake_mode != 1 &&
                       G.h_t >= 300.0f / 60.0f) ? 2.0f : 1.0f;
        G.h_anim_t += dt * speed;
        fake_h_audio(prev, G.h_anim_t, G.h_fake_mode, G.h_fake_stage);
        /* GamePhase shows the shared LevarGachaView while State_Pl_Fuck is
         * active.  Each Navigate press on either side decrements
         * PlayerDownCount; at zero it clears SaiminFlame, enters Damage and
         * calls FuckEndAction.  This is the same 5-press escape used by the
         * downed state, not a separate hypnosis-only gauge. */
        if (in->left && !G.prev_left) { G.h_presses++; G.gauge_key_side = 1; }
        if (in->right && !G.prev_right) { G.h_presses++; G.gauge_key_side = 2; }
        G.prev_left = in->left;
        G.prev_right = in->right;
        if (G.h_presses >= G.h_need) {
            end_h_rescue();
            return;
        }
        /* _fuckCounter==450 raises GameOverCngFlg.  The escape above is the
         * only way out before that; the 950 loop is unreachable because
         * GamePhase returns during the 5 s game-over transition. */
        if (G.h_t >= 450.0f / 60.0f) {
            G.h_break = 1;
            G.h_fake_stage = 2;
            G.h_anim_t = 0.0f;
            G.h_id = (G.h_fake_mode == 3) ? 14 :
                     (G.h_fake_mode == 5) ? 15 : 13;
            /* GameOverCngFlg: GamePhase freezes the world and transitions
             * after five more seconds. */
            G.h_gameover_t = 5.0f;
        }
    } else {
        float prev = G.h_anim_t;
        G.h_anim_t += dt;   /* animator.speed=1 on the break clip */
        fake_h_audio(prev, G.h_anim_t, G.h_fake_mode, G.h_fake_stage);
        G.h_gameover_t -= dt;
        if (G.h_gameover_t <= 0.0f) {
            int id = G.h_id;
            /* The capture is finished.  Close its pair stream before the
             * GameOverSceneCng fade; the draw path keeps the captured clone
             * from falling through to its 48x60 debug placeholder. */
            if (G.hfake_loaded) {
                pack_stream_close(&G.hfake);
                G.hfake_loaded = 0;
            }
            begin_gameover_fade(id);
            return;
        }
    }

    /* The fake clone's in-world H is a capture scene too: settle it onto the
     * player's walkway before pinning. */
    capture_settle_ground(e, dt);
    /* FuckingUpdateAction pins the player to CameraPostion. */
    G.px = e->x;
    G.py = e->y + PL_HH;
    G.pvx = G.pvy = 0.0f;
    G.on_ground = 0;
    e->anim_t = G.h_anim_t;
}

static void update_world_capture(const Input *in, float dt)
{
    G.h_t += dt;
    G.h_zoom_t += dt;

    Enemy *e = (G.h_enemy >= 0 && G.h_enemy < G.nenemies) ?
               &G.enemies[G.h_enemy] : NULL;

    if (!G.h_break) {
        if (G.h_enemy_id == 12) {
            /* State_Boss2_Hobaku: syasei at HP<=0; otherwise one 3 HP hit
             * per animator pass (see the schedule below).  There is no
             * 450-frame break. */
            float prev_at = G.h_anim_t;
            G.h_anim_t += dt;
            capture_audio_events(prev_at, G.h_anim_t, 0);
            if (G.hp <= 0) {
                G.h_break = 1;
                G.h_phase = 1;
                G.h_anim_t = 0.0f;
                G.h_gameover_t = 6.0f;   /* 1 s to flag + 5 s Cng */
                goto pin_capture;
            }
            G.h_hp_drain_t += dt;
            /* State_Boss2_Hobaku loops "success" (0.31 s) once, then the
             * boss_2 controller's success -> H transition loops "H" (0.35 s).
             * NowAnimeTime() % 1 > .5 drains at 0.155 s, then 0.485 + .35 k;
             * _dmgFlg clears again below 0.4 before each new drain. */
            float drain_at = (G.h_hp_drain_n == 0) ? 0.155f
                          : 0.485f + 0.350f * (float)(G.h_hp_drain_n - 1);
            if (G.h_hp_drain_t >= drain_at) {
                G.h_hp_drain_n++;
                G.hp -= 3;
                if (G.hp <= 0) {
                    G.hp = 0;
                    G.h_break = 1;
                    G.h_phase = 1;
                    G.h_anim_t = 0.0f;
                    /* The next update sees HP<=0 and schedules the same
                     * 1 s DelayedCall + 5 s GameOverCng transition. */
                    G.h_gameover_t = 6.0f;
                    goto pin_capture;
                }
            }
            if (in->left && !G.prev_left) { G.h_presses++; G.gauge_key_side = 1; }
            if (in->right && !G.prev_right) { G.h_presses++; G.gauge_key_side = 2; }
            G.prev_left = in->left;
            G.prev_right = in->right;
            if (G.h_presses >= G.h_need) {
                end_h_rescue();
                return;
            }
            goto pin_capture;
        }
        float prev_at = G.h_anim_t;
        G.h_anim_t += dt * capture_anim_speed();
        capture_audio_events(prev_at, G.h_anim_t, 0);
        if (in->left && !G.prev_left) { G.h_presses++; G.gauge_key_side = 1; }
        if (in->right && !G.prev_right) { G.h_presses++; G.gauge_key_side = 2; }
        G.prev_left = in->left;
        G.prev_right = in->right;
        if (G.h_presses >= G.h_need) {
            end_h_rescue();
            return;
        }
        if (G.h_t >= 7.5f) {
            /* 450 f: orgasm drawing, gauge removed.  The remaining 750
             * frames of _fuckingFlame are 12.5 s. */
            G.h_break = 1;
            G.h_phase = 1;
            /* WhiteMon's break clip is the same Fuck loop at 0.2x (PC only
             * sets animator.speed); restarting it would jump the pose and
             * re-base its 1.2 s SE events.  Every other captor swaps to an
             * orgasm/syasei clip here. */
            if (G.h_enemy_id != 10) G.h_anim_t = 0.0f;
            const CaptureProfile *profile = capture_profile(G.h_enemy_id);
            G.h_gameover_t = normal_capture_fail_delay(
                profile ? profile->gameover_delay : 12.5f);
        }
    } else {
        /* Enemy Fuck state still updates after LeverGachaBreakFlg.  At frame
         * 950 (500 frames after the break) it resets _fuckCounter and plays
         * loop / sex_loop / H_loop at speed 1 until GamePhase's frame-1200
         * loss.  The 1250/1400 branches come after that loss and never show. */
        if (G.h_phase == 1 && G.h_enemy_id != 12 &&
            G.h_t >= 950.0f / 60.0f) {
            G.h_phase = 2;
            /* State_WhiteMon_Fuck's 950 branch only resets the counter and
             * animator.speed: the same Fuck clip keeps running, so restarting
             * its time would jump the pose and shift its authored SE events.
             * The spider swaps to sex2 there and the level-3 captors reset. */
            if (G.h_enemy_id != 10) {
                G.h_anim_t = 0.0f;
                if (e) e->anim_t = 0.0f;
            }
        }
        float prev_at = G.h_anim_t;
        G.h_anim_t += dt * capture_anim_speed();
        capture_audio_events(prev_at, G.h_anim_t, G.h_phase);
        G.h_gameover_t -= dt;
        if (G.h_gameover_t <= 0.0f) {
            G.fake_h_cam = 0;
            begin_gameover_fade(G.h_id);
            return;
        }
    }

pin_capture:
    /* Settle a mid-air grab onto the player's floor before pinning.  The
     * captor and the pinned player fall together, so the authored pair never
     * plays against open air. */
    capture_settle_ground(e, dt);
    /* FuckingUpdateAction: keep the player pinned to FuckingCameraPostion. */
    if (e) {
        float cam_x, cam_y;
        capture_camera_offset(e->id, e->dir, &cam_x, &cam_y);
        G.px = e->x + cam_x;
        G.py = e->y + cam_y + PL_HH;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        e->anim_t = G.h_anim_t;
    }
}

static void update_h(const Input *in, float dt)
{
    /* GamePhase.PhaseUpdate ticks FunbariFlame before the capture gauge.
     * The timer must not freeze inside the H: a knockdown window saved for
     * the whole capture would open Game Over on the first lethal touch after
     * the escape, which is the reported fake-Udonge auto game over. */
    if (G.down_funbari > 0) G.down_funbari--;
    if (G.h_world == 2) {
        /* PC PhaseUpdate keeps every other actor alive until GameOverCngFlg
         * is raised at frame 450, then returns before all further updates. */
        if (!G.h_break) {
            for (int i = 0; i < G.nenemies; i++) {
                if (i == G.h_enemy || G.enemies[i].dead || !G.enemies[i].active)
                    continue;
                update_enemy(&G.enemies[i], dt);
                if (G.state != ST_H) return;
            }
            update_bullets(dt);
        }
        update_fake_h(in, dt);
        /* The fake clone pins the player to the captor.  ProCamera2D still
         * runs in LateUpdate during the H, so follow the pinned pair instead
         * of leaving the camera at the pre-grab position. */
        update_camera(dt);
        return;
    }
    if (G.h_world == 1) {
        /* PC PhaseUpdate keeps every active enemy and bullet ticking during a
         * world capture.  Only the captor is owned by the Fuck state.  The
         * spider raises GameOverCngFlg at its break, which makes PhaseUpdate
         * return before those updates for the remaining 5 s + fade. */
        /* Once GameOverCngFlg is set, PC PhaseUpdate returns before enemy and
         * bullet updates.  WhiteMon/spider/Boss2/fake set it at their break. */
        int freeze_actors = G.h_break && G.h_enemy_id >= 10 &&
                            G.h_enemy_id <= 15;
        if (!freeze_actors) {
            for (int i = 0; i < G.nenemies; i++) {
                if (i == G.h_enemy || G.enemies[i].dead || !G.enemies[i].active)
                    continue;
                update_enemy(&G.enemies[i], dt);
                if (G.state != ST_H) return;
            }
            update_bullets(dt);
        }
        update_world_capture(in, dt);
        return;
    }
    G.h_t += dt;
    G.h_snd_t -= dt;

    /* A normal grab uses the down lever gauge: mash out before the 450-frame
     * break.  Boss capture and the short forced grabs do not allow this.
     * The red slime is the one capture with a different window: its gauge is
     * active only during the 3 s H0 Face state.  After that RedSlimeMoveStart
     * hides the gauge and the HP-driven InBody/Move/Output sequence runs. */
    int red_face = (G.h_id == 8 && G.h_t < RED_FACE_END);
    if (!G.h_break && (G.h_id != 8 || red_face)) {
        if (in->left && !G.prev_left) { G.h_presses++; G.gauge_key_side = 1; }
        if (in->right && !G.prev_right) { G.h_presses++; G.gauge_key_side = 2; }
        G.prev_left = in->left;
        G.prev_right = in->right;
        if (G.h_presses >= G.h_need) {
            if (G.h_id == 8) end_red_slime_face_escape();
            else end_h_rescue();
            return;
        }
    }
    if (G.h_snd_t <= 0.0f && !G.h_break && G.h_id != 8) {
        char se[24];
        if (G.h_id == 13 || G.h_id == 14 || G.h_id == 15)
            enemy_se("NISEudonge__piston");
        else {
            snprintf(se, sizeof(se), "Kutyu_%d", G.h_snd_i % 9);
            enemy_se(se);
        }
        G.h_snd_i++;
        G.h_snd_t = 0.42f;
    }

    if (G.h_id == 8) {
        /* The HP<=0 arm started the loss fade; nothing left to simulate. */
        if (G.h_break) return;
        /* PC keeps BulletCollect ticking during the in-world engulf.  A
         * further RedSlimeBullet must reach the player hitbox and raise
         * redSlimeCount in Face/InBody/Move. */
        update_bullets(dt);
        /* A red-slime ball can catch Udonge in mid-air.  State_Pl_RedSlime_*
         * keeps the player's Rigidbody2D falling during the engulf, so apply
         * her normal gravity until she reaches the walkway; otherwise the
         * whole capture animation played with her suspended in the air. */
        float feet = G.py - PL_HH;
        float floor = capture_floor_at(G.px, feet);
        if (!G.on_ground || (floor > -10000.0f && feet > floor + 0.06f)) {
            /* Fall to the authored walkway under the engulf.  Using the
             * capture floor (not the normal collision walk, which can catch
             * a web or one-way lip and hover with on_ground clear) guarantees
             * a mid-air grab always reaches the floor during the animation. */
            G.pvx = 0.0f;
            G.pvy -= GRAVITY * dt;
            if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
            float ny = feet + G.pvy * dt;
            if (floor > -10000.0f && ny <= floor + 0.001f) {
                ny = floor;
                G.pvy = 0.0f;
                G.on_ground = 1;
            }
            G.py = ny + PL_HH;
        }
        update_camera(dt);
        /* PC State_Pl_RedSlime_*: H0 face for 180 frames, H1.1 in-body
         * (Muteki=300), H2/H3 Move at 20% speed until Muteki runs out, H4 ->
         * H4_1, then H5 for 1 s per red-slime hit draining floor(MaxHp/6),
         * then H6 for 3 s of state time.  The player is spat out into
         * State_Pl_Damage. */
        const float face_end = RED_FACE_END;
        const float inbody_end = RED_INBODY_END;         /* H1.1 length */
        const float move_end = RED_MOVE_END;
        const float h4_end = RED_H4_END;                 /* H4 length */
        const float h4_1_end = RED_H4_1_END;             /* controller H4->H4_1 */
        /* H5 is a 9-frame loop (0.92 s), but Output switches to H6 when
         * NowAnimeTime() > redSlimeCount.  That state time is in seconds, so
         * H5 holds for 1.0 s per count; its damage key fires at 0.95 s. */
        const float h5_dur = RED_H5_DUR;
        float h5_end = h4_1_end + h5_dur * (float)G.red_count;
        /* H6 is a 1.6 s loop, but Output waits for NowAnimeTime() > 3, i.e.
         * three seconds of state time (not three 1.6 s loops). */
        float end_t = h5_end + RED_H6_DUR;

        if (G.h_t < face_end) {
            G.h_phase = 0;
        } else if (G.h_t < inbody_end) {
            if (G.h_phase == 0) {
                /* Face.OnExit and the coroutine both call
                 * RedSlimeMoveStartAction, so the next down requirement rises
                 * twice on a timeout, exactly as it does on an escape. */
                G.down_need += escape_press_need(10) * 2;
            }
            G.h_phase = 1;
        } else if (G.h_t < move_end) {
            G.h_phase = 2;
            /* H2/H3 Move: PlayerMovePre speed 0.2 (base speed 4). */
            float mv = 0;
            if (in->left && !in->right) mv = -0.8f;
            else if (in->right && !in->left) mv = 0.8f;
            G.pvx = mv;
            if (mv != 0) player_move(mv * dt, 0);
        } else if (G.h_t < h4_end) {
            G.h_phase = 3;
        } else if (G.h_t < h4_1_end) {
            G.h_phase = 4;
        } else if (G.h_t < h5_end) {
            G.h_phase = 5;
            /* H5's damage key is at animator time > 0.95 s into each second. */
            int n = (int)(G.h_t - h4_1_end + 0.05f);
            if (n > G.red_count) n = G.red_count;
            while (G.red_dmg_n < n) {
                G.red_dmg_n++;
                G.h_hp -= G.maxhp / 6;
                G.hp = G.h_hp > 0 ? G.h_hp : 0;
                enemy_se("Syasei_0");
            }
        } else if (G.h_t < end_t) {
            G.h_phase = 6;
        } else {
            G.h_phase = 7;
            G.hp = G.h_hp > 0 ? G.h_hp : 0;
            if (G.hp <= 0) {
                /* The engulf is over; only the authored fade to the loss CG
                 * remains.  h_break keeps draw_red_h_world from re-uploading
                 * H6 after the sheets were released. */
                G.h_break = 1;
                release_red_h_player_art();
                begin_gameover_fade(8);
                return;
            }
            G.state = ST_PLAY;
            /* RedSlimeEndAction starts State_Pl_Damage, the same 1 s Dmg
             * state FuckEndAction uses (DamageFlame 60), not a shorter 0.5 s
             * stun. */
            G.damage_t = 60;
            G.damage_anim = rand() & 1;
            G.pstate = PS_DAMAGE;
            G.invuln = 120;
            G.pstate_t = 0;
            if (G.h_loaded) { pack_stream_close(&G.hstage); G.h_loaded = 0; }
            /* The engulf re-uploaded the player's red_H sheets; give them
             * back.  The in-world arm never released the stage, so it must
             * not reload it (that would double its texture upload). */
            release_red_h_player_art();
            if (G.h_world == 3) {
                G.h_world = 0;
            } else {
                if (G.loaded && !pack_stage_gl_reload(&G.stage))
                    load_stage(G.stage_index);
                if (G.loaded) preload_stage_npcs();
            }
            G.h_active = 0;
            G.h_t = 0;
        }
        return;
    }

    if (!G.h_break && G.h_t >= 7.5f) {
        G.h_break = 1;
        G.h_phase = 1;
        if (G.h_id == 13 || G.h_id == 14 || G.h_id == 15)
            enemy_se("NISEudonge_ejaculation");
        else
            enemy_se("Syasei_0");
        if (G.h_id == 10 || G.h_id == 11 || G.h_id == 13 ||
            G.h_id == 14 || G.h_id == 15) {
            G.h_gameover_t = 5.0f;      /* GameOverCng 5 s, then fade + hold */
        } else {
            /* GamePhase's _fuckingFlame has already counted the 450 frames
             * before this break.  It fires at 1,200 total, i.e. 12.5 s after
             * the break, minus any time spent down before FuckStart.
             * begin_gameover_fade then adds the PC's 1 s FadeIn + 1 s hold. */
            G.h_gameover_t = normal_capture_fail_delay(12.5f);
        }
    }

    if (G.h_t >= 7.5f && G.h_id != 12 && G.h_snd_t <= 0.0f) {
        char se[24];
        if (G.h_id == 13 || G.h_id == 14 || G.h_id == 15)
            enemy_se("NISEudonge__piston");
        else {
            snprintf(se, sizeof(se), "Kutyu_%d", G.h_snd_i % 9);
            enemy_se(se);
        }
        G.h_snd_i++;
        G.h_snd_t = 0.55f;
    }

    if (G.h_break) {
        G.h_gameover_t -= dt;
        if (G.h_gameover_t <= 0.0f) {
            begin_gameover_fade(G.h_id);
        }
    }
}

static int stage1_room_at(float x, float y)
{
    int found = -1;
    for (int i = 0; i < STAGE1_ROOM_COUNT; i++) {
        const CamRoom *r = &STAGE1_ROOMS[i];
        if (x >= r->x - r->w * 0.5f && x <= r->x + r->w * 0.5f &&
            y >= r->y - r->h * 0.5f && y <= r->y + r->h * 0.5f)
            found = i;
    }
    return found;
}

static void update_camera(float dt)
{
    float halfw = VIEW_W / (2.0f * PPU);
    float halfh = VIEW_H / (2.0f * PPU);
    float tx, ty;
    float death_cam = (G.stage_index == 5) ? 1.5f : 4.4f;
    int boss_cam = G.stage_index >= 3 && G.boss_has_cam &&
                   (G.boss_state == 1 || G.boss_state == 2 ||
                    (G.boss_state == 3 && G.boss_dead_t < death_cam));
    if (boss_cam) {
        /* ProCamera2D CameraTargets[0] switches to BossCameraTgt when the
         * boss trigger fires, and returns to the player after the death FX. */
        tx = G.boss_camx;
        ty = G.boss_camy;
    } else if (G.stage_index >= 3) {
        /* The three boss scenes target the Player transform directly and have
         * no CameraTargetView.  Stage 3 is level7, not a boss scene: it has a
         * CameraTargetView child, so it falls through to the normal lead
         * branch below. */
        tx = G.px;
        ty = G.py - PL_HH;
    } else {
        /* PC CameraTargetView leads the player by up to 0.8 units in the
         * facing direction and clamps its vertical lead to the same 0.8
         * based on its ground raycast. */
        float look_speed = 1.6f * dt;  /* 2/75 per 60 Hz Update */
        if (G.facing > 0) {
            if (G.cam_look_x < 0.8f) {
                G.cam_look_x += look_speed;
                if (G.cam_look_x > 0.8f) G.cam_look_x = 0.8f;
            }
        } else if (G.cam_look_x > -0.8f) {
            G.cam_look_x -= look_speed;
            if (G.cam_look_x < -0.8f) G.cam_look_x = -0.8f;
        }
        /* CameraTargetView.masterObject is the Player transform, which sits
         * at the bottom of the body collider (G.py - PL_HH), not at the
         * sprite centre. */
        float look_base = (G.stage_index == 2)
                              ? G.py + STAGE3_CAM_ROOT_DY
                              : G.py - PL_HH;
        float probe_x = G.px + G.cam_look_x;
        float look_ground = pack_floor_top(&G.stage, probe_x - 0.05f,
                                           probe_x + 0.05f,
                                           look_base + G.cam_look_y + 0.05f,
                                           1.5f);
        /* CameraTargetView clamps both Y directions with _moveXMax (0.8).
         * _moveYMax (1.5) is serialized but never read by the component.
         * The old -1.5 floor let the camera sink 0.7 units lower than PC and
         * made it dive toward a tunnel/ledge before Udonge reached the edge. */
        int wall_blocked = 0;
        if (G.stage_index != 2 && look_ground <= -10000.0f) {
            /* A wall immediately in front of the look-ahead ray returns no
             * floor because the sample starts inside the rock.  Hold the
             * normal standing lead there; a pit or ledge ahead is open air and
             * must keep the authored downward tilt. */
            float under = pack_floor_top(&G.stage, G.px - 0.05f,
                                          G.px + 0.05f, look_base + 0.35f,
                                          1.5f);
            float stage_l = G.stage.ox;
            float stage_r = G.stage.ox + (float)G.stage.gw * G.stage.cell;
            int outside = G.stage.gw > 0 &&
                (probe_x < stage_l || probe_x > stage_r);
            /* Stage 2's target can sit past the walkway's end, over the gap
             * beside the wall.  The PC ray still starts inside the rock there
             * and reports a hit, so the geometry test must not depend on a
             * floor below the player. */
            wall_blocked =
                (G.stage_index == 1 &&
                 stage2_cam_solid_at(probe_x, look_base + 0.25f,
                                     look_base + 0.95f)) ||
                (under > -10000.0f &&
                 (outside ||
                  pack_aabb_solid(&G.stage, probe_x - 0.04f,
                                  look_base + 0.25f, probe_x + 0.04f,
                                  look_base + 0.95f)));
        }
        if (look_ground > -10000.0f || wall_blocked) {
            /* Floor ahead, or a wall that must hold the normal standing lead:
             * recover to +0.8, never below it. */
            if (G.cam_look_y < 0.8f) {
                G.cam_look_y += look_speed;
                if (G.cam_look_y > 0.8f) G.cam_look_y = 0.8f;
            }
        } else {
            float far_ground = pack_floor_top(&G.stage, probe_x - 0.05f,
                                              probe_x + 0.05f,
                                              look_base + G.cam_look_y + 0.05f,
                                              1.5f + look_speed * 2.0f);
            if (far_ground <= -10000.0f && G.cam_look_y > -0.8f) {
                G.cam_look_y -= look_speed;
                if (G.cam_look_y < -0.8f) G.cam_look_y = -0.8f;
            }
        }
        tx = G.px + G.cam_look_x;
        ty = look_base + G.cam_look_y;
        /* level7's ProCamera2D has OffsetX=-0.18 relative (0.18 * screen
         * width / 2).  State_NUdonge_Fuck temporarily zeroes it; the normal
         * gameplay camera is shifted left by design. */
        if (G.stage_index == 2 && !G.fake_h_cam) tx += STAGE3_CAM_OFFSET_X;
        /* level7 has no camera hold: ProCamera2D starts at the authored Main
         * Camera (-15.16, 0.37) and SmoothApproach follows CameraTargetView
         * from the first frame.  A synthetic hold here froze the camera and
         * made it jump when released. */
    }

    if (G.stage_index == 0 && !boss_cam) {
        cam_room_wait -= dt;
        if (cam_room_wait <= 0.0f) {
            cam_room_wait = 0.1f;   /* ProCamera2DRooms UpdateInterval */
            int room = stage1_room_at(tx, ty);
            if (room >= 0 && room != cam_room) {
                const CamRoom *r = &STAGE1_ROOMS[room];
                cam_room = room;
                cam_room_l = r->x - r->w * 0.5f;
                cam_room_r = r->x + r->w * 0.5f;
                cam_room_b = r->y - r->h * 0.5f;
                cam_room_t = r->y + r->h * 0.5f;
                cam_room_bounds = 1;
                cam_room_snap = 1;  /* TransitionDuration = 0 */
            } else if (room < 0) {
                /* RestoreOnRoomExit is off in level3: keep the last room
                 * bounds when the target leaves every room. */
                cam_room = -1;
            }
        }
    }

    /* The visible PC clamp is ProCamera2DRooms: two rooms in Stage 1 and one
     * arena room in each boss scene.  Stage 2/3 have no rooms at all.  The
     * boss scenes also enable a numeric bottom boundary at -10, but the arena
     * room is always tighter, so it never changes the camera.  The old derived
     * stage-bounds clamp was not in the PC and let a high jump drag the camera
     * into the unpainted area above/below the level. */
    float minx = -1.0e9f, maxx = 1.0e9f, miny = -1.0e9f, maxy = 1.0e9f;
    if (cam_room_bounds) {
        if (cam_room_r - cam_room_l > 2 * halfw) {
            /* ProCamera2DRooms bounds the camera viewport to the room rect;
             * the serialized room is not already inset by the camera half
             * extents. */
            minx = fmaxf(minx, cam_room_l + halfw);
            maxx = fminf(maxx, cam_room_r - halfw);
        } else {
            minx = maxx = (cam_room_l + cam_room_r) * 0.5f;
        }
        if (cam_room_t - cam_room_b > 2 * halfh) {
            miny = fmaxf(miny, cam_room_b + halfh);
            maxy = fminf(maxy, cam_room_t - halfh);
        } else {
            miny = maxy = (cam_room_b + cam_room_t) * 0.5f;
        }
    }
    /* ProCamera2D smooths the raw camera target with
     * Horizontal/VerticalFollowSmoothness = 0.15, then numeric/room
     * boundaries clamp the resulting camera position. */
    /* ProCamera2D.Utils.SmoothApproach(_, previousTarget, target,
     * 1/0.15, deltaTime).  It extrapolates the target's own velocity, unlike
     * a first-order lag, so a steady fall does not leave the view behind. */
    if (!G.cam_smooth_init) {
        G.cam_smooth_x = tx;
        G.cam_smooth_y = ty;
        G.cam_prev_tx = tx;
        G.cam_prev_ty = ty;
        G.cam_smooth_init = 1;
    }
    float n = dt / 0.15f;
    if (n > 0.0001f) {
        float inv = 1.0f / n;
        float vx = (tx - G.cam_prev_tx) * inv;
        float vy = (ty - G.cam_prev_ty) * inv;
        G.cam_smooth_x = tx - vx +
            (G.cam_smooth_x - G.cam_prev_tx + vx) * expf(-n);
        G.cam_smooth_y = ty - vy +
            (G.cam_smooth_y - G.cam_prev_ty + vy) * expf(-n);
    } else {
        G.cam_smooth_x = tx;
        G.cam_smooth_y = ty;
    }
    G.cam_prev_tx = tx;
    G.cam_prev_ty = ty;
    tx = fmaxf(minx, fminf(maxx, G.cam_smooth_x));
    ty = fmaxf(miny, fminf(maxy, G.cam_smooth_y));
    /* Stage 2's ProCamera2DGeometryBoundaries clamp (see STAGE2_CAM_BOXES).
     * ProCamera2D hands the extension only this frame's delta, from the
     * camera's current position, so the raycast result limits the movement
     * instead of snapping the finished position out of a collider. */
    /* Stage 2's geometry clamp is exact.  The Stage 3 ray version traps the
     * camera against the lower-floor box: the follow freezes until a jump
     * changes the vertical delta.  Clamp the Stage 3 target position to the
     * same authored boxes instead, so the follow stays free and the camera
     * cannot drop into the pit below the floor. */
    if (G.stage_index == 1) {
        float dx = tx - G.camx, dy = ty - G.camy;
        geom_camera_clamp(&dx, &dy, G.camx, G.camy);
        tx = G.camx + dx;
        ty = G.camy + dy;
    } else if (G.stage_index == 2 && !G.fake_h_cam) {
        /* ProCamera2DGeometryBoundaries limits the camera viewport corners
         * against the authored MapGeometry boxes.  Use the same viewport-edge
         * inset as the PC component. */
        float minx = STAGE3_CAM_BOXES[0][2] + halfw;
        /* The right MapGeometry box is the invisible collision wall at
         * 90.208, not painted space.  level7's CameraBackImage and the
         * hallway art end at StageRightPoint 67.17; clamping the view's right
         * edge to that wall exposed the empty backdrop past the save point. */
        float maxx = STAGE3_BACK_RIGHT_X - halfw;
        float maxy = STAGE3_CAM_BOXES[1][1] - halfh;
        if (tx < minx) tx = minx;
        if (tx > maxx) tx = maxx;
        /* The PC camera's only vertical clamp is the authored MapGeometry
         * lower-floor box (STAGE3_CAM_BOXES (7), top -4.85885).  The old
         * walkway-floor clamp pinned the camera to the floor under the
         * player: the follow froze on every slope and only a jump lifted the
         * camera above the clamp, which is the reported "camera stops until
         * I jump" behavior.  It also overrode the opening start hold and
         * caused the reported dip.  Use the authored box so the camera
         * follows the player's feet and jumps like the PC. */
        float miny = STAGE3_CAM_BOXES[2][3] + halfh;
        if (ty < miny) ty = miny;
        if (ty > maxy) ty = maxy;
        /* PC's CameraTargetView lowers its target while the ground ray
         * misses.  The port keeps level7's standing lead at 0 to preserve the
         * authored start and lower-floor clamp, so a jump carried the whole
         * target upward and left the walkway below the screen until the fall.
         * Cap only Stage 3's upward travel while airborne; the floor stays in
         * the lower view, and the authored start/lower clamps stay intact. */
    }

    if (cam_room_snap) {
        G.camx = tx;
        G.camy = ty;
        G.cam_smooth_x = tx;
        G.cam_smooth_y = ty;
        cam_room_snap = 0;
    } else {
        G.camx = tx;
        G.camy = ty;
    }
    /* ProCamera2DPixelPerfect on level7: PixelsPerUnit 100, SnapCameraToGrid
     * on.  The follow state stays unsnapped; the camera transform used to
     * draw snaps to the 1/100 unit grid. */
    if (G.stage_index == 2) {
        G.camx = roundf(G.camx * PPU) / PPU;
        G.camy = roundf(G.camy * PPU) / PPU;
    }
}

/* Boss1View.paths, the authored closed route in level4.  DOTween walks it
 * once every 40 s with Catmull-Rom smoothing and LoopType.Restart. */
static const float BOSS1_PATH[7][2] = {
    { 0.00f, -0.85f }, { 2.34f, -1.54f }, { 3.83f, -0.85f },
    { 2.34f, -0.36f }, { -2.34f, -1.54f }, { -3.83f, -0.85f },
    { -2.34f, -0.36f },
};

/* Stage1Boss.Boss登場EffectCol and the boss_1_mouth controller.  The
 * explosion range collider is centred at (0,-0.7) and is 1.8x1.8; the long
 * explosion spawns at 2.331+1.05 = 3.381 s, attack_slow 0.5 s later, and
 * BossBtl/input exactly 2 s after that.  attack_slow plays the 0.56 s attack
 * clip at speed 0.3 and exits at normalized 0.6875, so it returns to loop
 * 1.28333 s later. */
#define BOSS1_FX_X       0.0f
#define BOSS1_FX_Y      (-0.7f)
#define BOSS1_FX_SIZE    1.8f
#define BOSS1_SHOW_T     3.381f
#define BOSS1_SLOW_T     3.881f
#define BOSS1_FIGHT_T    5.881f
#define BOSS1_SLOW_DUR   (0.56f * 0.6875f / 0.3f)
#define BOSS1_READY_T    (BOSS1_SLOW_T + BOSS1_SLOW_DUR)
#define BOSS1_AI_LEAD    (BOSS1_FIGHT_T - BOSS1_READY_T)

/* Stage3Boss.Boss登場EffectCol: bossView flies from the authored scene
 * position of ◆BossView◆ to BossInPostion in 1 s with Ease.OutQuart. */
#define BOSS3_INTRO_X0    7.28f
#define BOSS3_INTRO_Y0    4.31f
#define BOSS3_INTRO_X1  (-2.31f)
#define BOSS3_INTRO_Y1  (-0.49f)
/* DOTween stores a Catmull-Rom path with constant path percentage: time is
 * mapped to distance along the curve, not to equal parameter intervals.  The
 * seven authored segments have different lengths, so a uniform t made the
 * mouth race on the long sweeps and crawl on the short ones. */
#define BOSS1_PATH_SAMPLES (7 * 64)
static float boss1_path_dist[BOSS1_PATH_SAMPLES + 1];
static float boss1_path_total;
static int boss1_path_ready;

static void boss1_path_raw(float seconds, float *x, float *y)
{
    float u = fmodf(seconds / 40.0f, 1.0f) * 7.0f;
    int i = (int)floorf(u);
    float t = u - (float)i;
    const float (*p0)[2] = &BOSS1_PATH[(i + 6) % 7];
    const float (*p1)[2] = &BOSS1_PATH[i % 7];
    const float (*p2)[2] = &BOSS1_PATH[(i + 1) % 7];
    const float (*p3)[2] = &BOSS1_PATH[(i + 2) % 7];
    float t2 = t * t, t3 = t2 * t;
    *x = 0.5f * ((2.0f * (*p1)[0]) +
                 (-(*p0)[0] + (*p2)[0]) * t +
                 (2.0f * (*p0)[0] - 5.0f * (*p1)[0] + 4.0f * (*p2)[0] - (*p3)[0]) * t2 +
                 (-(*p0)[0] + 3.0f * (*p1)[0] - 3.0f * (*p2)[0] + (*p3)[0]) * t3);
    *y = 0.5f * ((2.0f * (*p1)[1]) +
                 (-(*p0)[1] + (*p2)[1]) * t +
                 (2.0f * (*p0)[1] - 5.0f * (*p1)[1] + 4.0f * (*p2)[1] - (*p3)[1]) * t2 +
                 (-(*p0)[1] + 3.0f * (*p1)[1] - 3.0f * (*p2)[1] + (*p3)[1]) * t3);
}

static void boss1_path_pos(float seconds, float *x, float *y)
{
    if (!boss1_path_ready) {
        float px = 0.0f, py = 0.0f;
        boss1_path_dist[0] = 0.0f;
        boss1_path_raw(0.0f, &px, &py);
        for (int i = 1; i <= BOSS1_PATH_SAMPLES; i++) {
            float nx, ny;
            boss1_path_raw(40.0f * (float)i / (float)BOSS1_PATH_SAMPLES,
                           &nx, &ny);
            float dx = nx - px, dy = ny - py;
            boss1_path_dist[i] = boss1_path_dist[i - 1] + sqrtf(dx * dx + dy * dy);
            px = nx;
            py = ny;
        }
        boss1_path_total = boss1_path_dist[BOSS1_PATH_SAMPLES];
        boss1_path_ready = 1;
    }
    if (boss1_path_total < 0.0001f) {
        *x = BOSS1_PATH[0][0];
        *y = BOSS1_PATH[0][1];
        return;
    }
    float target = fmodf(seconds / 40.0f, 1.0f) * boss1_path_total;
    int lo = 0, hi = BOSS1_PATH_SAMPLES;
    while (lo + 1 < hi) {
        int mid = (lo + hi) / 2;
        if (boss1_path_dist[mid] <= target) lo = mid;
        else hi = mid;
    }
    float span = boss1_path_dist[hi] - boss1_path_dist[lo];
    float f = span > 0.000001f
                  ? (target - boss1_path_dist[lo]) / span : 0.0f;
    boss1_path_raw(40.0f * ((float)lo + f) / (float)BOSS1_PATH_SAMPLES,
                   x, y);
}

/* Boss1View.armPopPostionL/R world points, and the authored inward sweep. */
static void boss1_spawn_arm(Enemy *boss, int right)
{
    float ax = right ? 5.45f : -5.56f;
    float ay = -3.0f;
    Enemy *arm = spawn_enemy_at(41, ax, ay);
    if (!arm) return;
    arm->spawn_cd = 500;
    arm->dir = right ? -1 : 1;
    /* Boss1Arm sprite: 2.24 tall with pivot y=0.14.  The centre is
     * 0.8064 above the authored transform point.  State_Boss1Arm_Stand
     * captures transform.y - 0.5 as its base, so the visible centre settles
     * half a unit below the spawn point. */
    arm->base_y = ay - 0.5f + 0.8064f;
    arm->y = arm->base_y;
}

static void start_boss_fight(void)
{
    if (G.stage_index < 3 || G.boss_state != 0) return;
    G.boss_state = 1;
    G.boss_intro_t = 0.0f;
    if (G.stage_index == 4 || G.stage_index == 5) {
        /* Stage2Boss.In and Stage3Boss's trigger detach the light and DOMove
         * it from the position it has at the trigger; input unlocks before
         * the 1.5 s tween ends. */
        G.boss_light_x0 = G.px - 0.043f;
        G.boss_light_y0 = G.py - PL_HH + 0.578f;
        G.boss_light_t = 0.0f;
    }
    G.boss_shown = 0;
    G.boss_se_played = 0;
    G.boss_path_t = 0.0f;
    G.boss_fx_step = 0;
    G.clear_fx_done = 0;
    G.clear_fx_t = 0.0f;
    /* Only Stage1Boss runs a camera ShakeLoop during its introduction;
     * Stage2Boss/Stage3Boss trigger callbacks do not shake ProCamera2D. */
    G.shake = (G.stage_index == 3) ? 0.35f : 0.0f;
    /* PC boss1View starts inactive and is only SetActive after the explosion
     * sequence (~3.4 s); the wall and camera target are set at the trigger. */
    G.pvx = G.pvy = 0;
    for (int i = 0; i < G.nenemies; i++) {
        if (G.enemies[i].boss) {
            G.enemies[i].active = 0;
            G.enemies[i].anim_t = 0;
            G.enemies[i].ai_t = 0;
        }
    }
    /* Stage2Boss/Stage3Boss activate bossView inside the trigger callback.
     * Stage1Boss keeps it inactive until the authored 3.381 s show. */
    if (G.stage_index >= 4) {
        for (int i = 0; i < G.nenemies; i++) {
            Enemy *b = &G.enemies[i];
            if (!b->boss) continue;
            b->active = 1;
            b->phase = 0;
            if (G.stage_index == 4) {
                /* GameSceneBase.SetEnemyPool starts Boss2View in
                 * State_Boss2_Fall, not Wait.  Case 12's fall branch applies
                 * gravity and enters Wait only after OnGroundHit. */
                b->ai_state = 4;
                b->ai_t = 0.0f;
                b->vx = b->vy = 0.0f;
                b->on_ground = 0;
            } else if (G.stage_index == 5) {
                /* Stage3Boss starts the visible view at ◆BossView◆ and flies
                 * it to BossInPostion before the Float state starts. */
                b->x = BOSS3_INTRO_X0;
                b->y = BOSS3_INTRO_Y0;
                b->phase = 1;
                b->ai_t = 1.01f;
            }
        }
        if (G.stage_index == 5) enemy_se("Dragon_Attack_1");
    }
    for (int i = 0; i < G.nprops; i++) {
        if (G.props[i].type == 8) G.props[i].active = 1;
    }
}

static void enter_ending(void)
{
    release_stage_art();
    restore_ui_after_stage();
    load_ed_assets();
    load_oped_text_assets();
    G.state = ST_ENDING;
    G.ending_page = 0;
    G.ending_t = 0;
    G.ed_lock = 1;
    audio_play_bgm("0_Title");
}

static void enter_clear_screen(void)
{
    int stage_no = G.stage_index - 2;   /* boss1 -> 1, boss2 -> 2, boss3 -> 3 */
    if (stage_no < 1) stage_no = 1;
    if (stage_no > 3) stage_no = 3;
    G.clear_stage = stage_no;
    load_clear_assets();
    G.cleared |= (1 << G.stage_index);
    save_save();
    G.state = ST_CLEAR;
    G.time = 0.0f;
    G.clear_fx_done = 0;
    G.clear_fx_t = 0.0f;
    G.clear_reveal_t = 0.3f;   /* StageClearSceneBase.In FadeOut(0.3) */
    G.sel = 0;
    G.prev_left = G.prev_right = 0;
    /* StageClearSceneBase.In uses ME.Play, not the looping BGM manager. */
    audio_play_bgm_once("WinBgm");
}

#if UDONGE_PREVIEW == 78
/* Controlled Stage-2 WhiteMon drawing test.  The player is pinned at one point
 * on the walkway (no input, no gravity or slide motion).  The real WhiteMon
 * Shot state fires once to her left and once to her right; Stand and its search
 * charge are skipped because this is a drawing test, not an AI path test.  For
 * the 残尿 still the same real state runs to its frame-11 branch with the main
 * shot suppressed.  The sequence holds each drawing for 5 s; a capture script
 * photographs each hold from the Vita3K window. */
static int p78_phase = -1;
static int p78_hold;
static unsigned int p78_hold_start;
static float p78_player_x = 58.2f;
static float p78_floor = -2.209f;
static float p78_camx = 60.0f;

static Enemy *p78_white(void)
{
    for (int i = 0; i < G.nenemies; i++)
        if (G.enemies[i].id == 10 && !G.enemies[i].dead)
            return &G.enemies[i];
    return NULL;
}

/* Stage 2 has more than one WhiteMon spawn.  Keep only the controlled one so
 * a second idle actor cannot be mistaken for the firing actor in a still. */
static void p78_hide_other_white(Enemy *keep)
{
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->id == 10)
            npc_diag("p78 enemy i=%d id=%d active=%d x=%.3f y=%.3f keep=%d",
                     i, e->id, e->active, (double)e->x, (double)e->y,
                     e == keep);
        if (e != keep && e->id == 10) e->active = 0;
        /* Stage-2 spiders stand in front of this walkway and hide the
         * WhiteMon drawings.  This probe is about the WhiteMon art only. */
        if (e->id == 11) e->active = 0;
    }
}

static void p78_pin(void)
{
    G.px = G.safe_x = p78_player_x;
    G.py = G.safe_y = p78_floor + PL_HH;
    G.pvx = G.pvy = 0.0f;
    G.on_ground = 1;
    G.pstate = PS_STAND;
    G.pstate_t = 0;
    G.camx = G.cam_smooth_x = G.cam_prev_tx = p78_camx;
    G.camy = G.cam_smooth_y = G.cam_prev_ty = -1.70f;
}

static void p78_setup(float wx, int dir, float px, float camx)
{
    Enemy *e = p78_white();
    if (!e) return;
    p78_hide_other_white(e);
    float floor = pack_floor_top(&G.stage, wx - 0.4f, wx + 0.4f,
                                 -1.0f, 4.0f);
    if (floor < -1000.0f) floor = -2.209f;
    p78_player_x = px;
    p78_floor = floor;
    p78_camx = camx;
    e->x = wx;
    e->y = floor + e->h * 0.254888f;
    e->vx = e->vy = 0.0f;
    e->on_ground = 1;
    e->dir = dir;
    /* Controlled trigger: enter the authored Shot state directly instead of
     * waiting for PlayerSeach_Stay at this displaced position.  The state
     * itself still fires the real main and 残尿 shots on their authored
     * WhiteMon 23/26 frames. */
    e->ai_state = 1;
    e->anim_t = 0.0f;
    e->ai_t = 0.0f;
    e->wait_frames = 0;
    e->atk_wait = 0;
    e->phase = 1;
    e->shot_flags = 0;
    G.facing = dir;
    G.down = 0;
    G.invuln = 600;
    G.damage_t = 0;
    G.suberu_t = 0;
    G.zamen_alpha = 0.0f;
    G.zamen_fade_t = 0.0f;
    G.nbullets = 0;
    p78_pin();
    npc_diag("p78 setup white=(%.3f,%.3f) player=(%.3f,%.3f) floor=%.3f dir=%d cam=%.3f",
             (double)e->x, (double)e->y, (double)G.px, (double)G.py,
             (double)floor, dir, (double)camx);
}

static void p78_freeze(const char *what, float age, float x, float y)
{
    p78_hold = 1;
    p78_hold_start = sceKernelGetProcessTimeLow();
    /* The still must not carry a hit blink, white zamen overlay or damage
     * pose from the advance frames.  These are draw-state changes only. */
    G.invuln = 0;
    G.damage_t = 0;
    G.suberu_t = 0;
    G.zamen_alpha = 0.0f;
    G.zamen_fade_t = 0.0f;
    G.down = 0;
    G.pstate = PS_STAND;
    p78_pin();
    npc_diag("p78 hold %s age=%.3f x=%.3f y=%.3f px=%.3f dir=%d anim=%.3f",
             what, (double)age, (double)x, (double)y, (double)G.px,
             p78_white() ? p78_white()->dir : 0,
             p78_white() ? (double)p78_white()->anim_t : 0.0);
}

static int p78_begin_frame(void)
{
    if (!p78_hold) return 1;
    if ((unsigned int)(sceKernelGetProcessTimeLow() - p78_hold_start) <
        5000000u)
        return 0;
    p78_hold = 0;
    switch (p78_phase) {
    case 1:
        p78_phase = 2;          /* keep the same real main shot, now airborne */
        p78_camx = 58.0f;       /* keep the left air drawing clear of the HUD */
        break;
    case 2:
        p78_setup(56.0f, 1, 58.2f, 56.0f);
        p78_phase = 3;
        break;
    case 3:
        p78_phase = 4;
        break;
    case 4:
        p78_setup(55.5f, 1, 58.2f, 56.5f);
        {
            Enemy *e = p78_white();
            if (e) {
                /* Run the real Shot state to WhiteMon frame 11 and let its
                 * 残尿 branch spawn the prefab.  Flag 1 marks the main shot as
                 * already fired, so this still contains only the 残尿 path. */
                e->ai_state = 1;
                e->anim_t = 0.0f;
                e->shot_flags = 1;
                npc_diag("p78 zannyo armed x=%.3f y=%.3f dir=%d",
                         (double)e->x, (double)e->y, e->dir);
            }
        }
        p78_phase = 5;
        break;
    case 5:
    case 6:
        /* Hold the landed drawing for the rest of the run. */
        p78_hold = 1;
        p78_hold_start = sceKernelGetProcessTimeLow();
        return 0;
    default:
        break;
    }
    return 1;
}

static void p78_check(void)
{
    if (p78_phase < 0) {
        p78_setup(60.0f, -1, 58.2f, 60.0f);
        if (p78_white()) p78_phase = 1;
        return;
    }
    if (p78_phase == 6) return;

    /* Hold the player exactly at the selected point; this is the controlled
     * part of the test, not a gameplay path. */
    p78_pin();

    Enemy *e = p78_white();
    if (!e) return;
    if (p78_phase == 1) {
        for (int i = 0; i < G.nbullets; i++) {
            Bullet *b = &G.bullets[i];
            if (b->kind == 9 && b->vy == 6.0f && b->vx < 0.0f &&
                b->age >= 0.05f) {
                p78_freeze("left_parent", b->age, b->x, b->y);
                return;
            }
        }
    } else if (p78_phase == 2) {
        for (int i = 0; i < G.nbullets; i++) {
            Bullet *b = &G.bullets[i];
            if (b->kind == 6 && b->age >= 0.10f) {
                p78_freeze("left_air", b->age, b->x, b->y);
                return;
            }
        }
    } else if (p78_phase == 3) {
        for (int i = 0; i < G.nbullets; i++) {
            Bullet *b = &G.bullets[i];
            if (b->kind == 9 && b->vy == 6.0f && b->vx > 0.0f &&
                b->age >= 0.05f) {
                p78_freeze("right_parent", b->age, b->x, b->y);
                return;
            }
        }
    } else if (p78_phase == 4) {
        for (int i = 0; i < G.nbullets; i++) {
            Bullet *b = &G.bullets[i];
            if (b->kind == 6 && b->age >= 0.10f) {
                p78_freeze("right_air", b->age, b->x, b->y);
                return;
            }
        }
    } else if (p78_phase == 5) {
        for (int i = 0; i < G.nbullets; i++) {
            Bullet *b = &G.bullets[i];
            /* 0.16 s after touching the floor the parent is gone and the
             * landed 残尿 drawing is on its own. */
            if (b->kind == 8 && b->landed && b->land_t <= 0.84f) {
                p78_freeze("landed", 1.0f - b->land_t, b->x, b->y);
                p78_phase = 6;
                return;
            }
        }
    }
}
#endif

#if UDONGE_PREVIEW == 20 || UDONGE_PREVIEW == 21 || UDONGE_PREVIEW == 22
static int g_prev_jump, g_prev_shot;
static void preview_script(void)
{
#if UDONGE_PREVIEW == 20 || UDONGE_PREVIEW == 21
    if (!g_prev_jump && G.time >= 2.0f) {
        g_prev_jump = 1;
        G.pvy = JUMP_VEL;
        G.on_ground = 0;
        dbg_log("preview jump px=%.3f feet=%.3f ow=%d", G.px,
                G.py - PL_HH, pack_aabb_solid_oneway(&G.stage, G.px - PL_HW,
                G.py - PL_HH, G.px + PL_HW, G.py + PL_HH, 0));
    }
#endif
    if (!g_prev_shot && G.time >= (UDONGE_PREVIEW == 22 ? 1.5f : 4.0f)) {
        g_prev_shot = 1;
        G.facing = 1;
        enter_shot(PS_SHOT_STAND);
        dbg_log("preview shot start px=%.3f py=%.3f", G.px, G.py);
    }
}
#endif

/* SceneMoveView.OnTriggerEnter2D uses the player's collider against the
 * authored trigger box.  The old end-of-stage check was px >= goal_x, which
 * fired at the gate's centre X and ignored its vertical span entirely. */
static int player_touches_goal(void)
{
    if (G.goal_is_box) {
        float pcx, pcy, phw, phh;
        player_body_box(&pcx, &pcy, &phw, &phh);
        return fabsf(pcx - G.goal_x) < G.goal_hw + phw &&
               fabsf(pcy - G.goal_y) < G.goal_hh + phh;
    }
    return G.px >= G.goal_x;
}

static void begin_scene_move(int target)
{
    /* SceneMoveView carries the entire PlayerData object into Stage1Boss. */
    G.fade_carry_hp = G.hp;
    G.fade_carry_invuln = G.invuln;
    G.fade_carry_damage = G.damage_t;
    G.fade_carry_saimin = G.saimin_t;
    G.fade_carry_jumps = G.jumps;
    G.fade_carry_down_need = G.down_need;
    G.fade_carry_pvy = G.pvy;
    G.fade_stage_target = target;
    G.fade_pending = 5;
    G.fade_state = 1;
    G.fade_t = 0.0f;
    G.fade_dur = 0.5f;   /* GameSceneBase.moveCol FadeIn(0.5) */
    G.fade_white = 0;    /* N_Fade prefab m_Color is black; PC never recolors it */
}


static void update_damage_numbers(float dt)
{
    for (int i = 0; i < MAX_DAMAGE_NUMBERS; i++) {
        DamageNumber *d = &G.damage_numbers[i];
        if (!d->active) continue;
        d->t += dt;
        /* DamageNumbersPro lifetime 1.0 s, then a 0.2 s fade-out. */
        if (d->t >= 1.2f) {
            d->active = 0;
            d->t = 1.2f;
        }
    }
}



#if UDONGE_PREVIEW == 102
/* Walk the upper Stage 2 walkway under the screenshot at x68-71.  This
 * reproduces the invisible step and logs the grounded/falling toggle. */
static void preview_p102_probe(void)
{
    static int init = 0, last = -1;
    if (!init && G.time > 2.0f) {
        init = 1;
        G.nenemies = 0;
        G.h_active = 0;
        G.down = 0;
        G.damage_t = 0;
        G.pstate = PS_STAND;
        G.px = 68.0f;
        G.py = -6.68f + PL_HH;   /* feet -6.68, on the v5 walkway */
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 1;
        G.invuln = 99999;
        G.hp = 100;
        G.camx = 68.0f;
        G.camy = -6.0f;
    }
    if (init && G.time > 2.4f && G.px < 72.0f)
        player_move(2.0f / 60.0f, 0.0f);
    int frame = (int)(G.time * 60.0f);
    if (init && frame != last && frame % 4 == 0) {
        last = frame;
        float feet = G.py - PL_HH;
        float floor = player_floor_top(G.px - PL_HW, G.px + PL_HW,
                                       feet, 0.04f, 0.60f);
        int body_solid = pack_aabb_solid(&G.stage, G.px + 0.02f,
                                         feet + 0.02f, G.px + 0.20f,
                                         feet + 1.20f);
        npc_diag("p102 t=%.2f px=%.3f feet=%.3f floor=%.3f gnd=%d pst=%d "
                 "pvx=%.2f solid=%d",
                 (double)G.time, (double)G.px, (double)feet, (double)floor,
                 G.on_ground, G.pstate, (double)G.pvx, body_solid);
    }
}
#endif

#if UDONGE_PREVIEW == 103
/* Drop onto the Stage 2 egg-pool waterline at x47.  The v5 foreground lip
 * must not support the player; feet should settle at the authored field
 * bottom near -13.71, not stand on the water at -12.90. */
static void preview_p103_probe(void)
{
    static int init = 0, last = -1;
    if (!init && G.time > 2.0f) {
        init = 1;
        G.nenemies = 0;
        G.h_active = 0;
        G.down = 0;
        G.damage_t = 0;
        G.pstate = PS_STAND;
        G.px = 47.0f;
        G.py = -12.30f + PL_HH;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.invuln = 99999;
        G.hp = 100;
        G.camx = 47.0f;
        G.camy = -11.8f;
        npc_diag("p103 drop on egg-pool waterline x47.0");
    }
    int frame = (int)(G.time * 60.0f);
    if (init && frame != last && frame % 6 == 0) {
        last = frame;
        float feet = G.py - PL_HH;
        float floor = player_floor_top(G.px - PL_HW, G.px + PL_HW,
                                      feet, 0.04f, 0.60f);
        int body_solid = pack_aabb_solid(&G.stage, G.px + 0.02f,
                                        feet + 0.02f, G.px + 0.20f,
                                        feet + 1.20f);
        npc_diag("p103 t=%.2f px=%.3f feet=%.3f floor=%.3f gnd=%d pst=%d "
                 "pvx=%.2f solid=%d overlap=%d",
                 (double)G.time, (double)G.px, (double)feet, (double)floor,
                 G.on_ground, G.pstate, (double)G.pvx, body_solid,
                 stage2_field_overlap());
    }
}
#endif

#if UDONGE_PREVIEW == 105
/* Stand on the normal x68 Stage 2 slope and let real pad input walk it.  This
 * logs the animation state every other frame so a one-frame fall pose is
 * visible in the test log. */
static void preview_p105_probe(void)
{
    static int init = 0, last = -1;
    if (!init && G.time > 2.0f) {
        init = 1;
        G.nenemies = 0;
        G.h_active = 0;
        G.down = 0;
        G.damage_t = 0;
        G.pstate = PS_STAND;
        G.px = 68.0f;
        G.py = -6.68f + PL_HH;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 1;
        G.invuln = 99999;
        G.hp = 100;
        G.camx = 68.0f;
        G.camy = -6.0f;
        npc_diag("p105 slope walk start");
    }
    int frame = (int)(G.time * 60.0f);
    if (init && frame != last && frame % 2 == 0) {
        last = frame;
        float feet = G.py - PL_HH;
        float floor = player_floor_top(G.px - PL_HW, G.px + PL_HW,
                                      feet, 0.04f, 0.60f);
        npc_diag("p105 t=%.2f px=%.3f feet=%.3f floor=%.3f gnd=%d pst=%d "
                 "pvy=%.2f pvx=%.2f",
                 (double)G.time, (double)G.px, (double)feet, (double)floor,
                 G.on_ground, G.pstate, (double)G.pvy, (double)G.pvx);
    }
}
#endif

#if UDONGE_PREVIEW == 107
/* Stage 2 slide collision probe.  Start the real SuberuFlame on the first
 * liquid slope, the WhiteMon bank and the long final slope, then log the
 * feet and speed.  A caught body holds px while pvx grows; a working slide
 * crosses the ramp and falls or follows the bank. */
static void preview_p107_probe(void)
{
    static int phase = 0, last = -1;
    if (phase == 0 && G.time > 2.0f) {
        phase = 1;
        G.nenemies = 0;
        G.h_active = 0;
        G.down = 0;
        G.damage_t = 0;
        G.pstate = PS_STAND;
        G.px = 64.0f;
        G.py = -2.42f + PL_HH;
        G.pvx = 0.0f;
        G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 420;
        G.invuln = 99999;
        G.hp = 100;
        G.camx = 65.0f;
        G.camy = -4.0f;
        npc_diag("p107 slide1 x64.0");
    }
    if (phase == 1 && G.time > 7.0f) {
        phase = 2;
        G.px = 67.0f;
        G.py = -5.82f + PL_HH;
        G.pvx = 0.0f;
        G.pvy = 0.0f;
        G.on_ground = 1;
        G.suberu_t = 420;
        G.camx = 68.0f;
        G.camy = -6.5f;
        npc_diag("p107 slide2 x67.0");
    }
    if (phase == 2 && G.time > 12.0f) {
        phase = 3;
        G.px = 79.6f;
        G.py = -5.14f + PL_HH;
        G.pvx = 4.0f;
        G.pvy = 0.0f;
        G.on_ground = 1;
        G.suberu_t = 420;
        G.camx = 81.0f;
        G.camy = -5.0f;
        npc_diag("p107 slide3 x79.6");
    }
    int frame = (int)(G.time * 60.0f);
    if (frame != last && frame % 6 == 0) {
        last = frame;
        float feet = G.py - PL_HH;
        float floor = player_floor_top(G.px - PL_HW, G.px + PL_HW,
                                       feet, 0.04f, 0.60f);
        float ang = player_ground_slope_rad() * 57.2958f;
        npc_diag("p107 t=%.2f ph=%d px=%.3f feet=%.3f floor=%.3f "
                 "pvx=%.2f gnd=%d pst=%d sub=%d ang=%.1f",
                 (double)G.time, phase, (double)G.px, (double)feet,
                 (double)floor, (double)G.pvx, G.on_ground, G.pstate,
                 G.suberu_t, (double)ang);
    }
}
#endif

#if UDONGE_PREVIEW == 108
/* Owner balance check: log the loaded Stage-2 red slime, the Stage-2 spider
 * hop flags, and (when the stage is present) the Stage-1 pillar cores or the
 * Stage-3 boss HP.  Also log the pop interval for the current stage. */
static void preview_p108_probe(void)
{
    static int logged = 0;
    if (logged || G.time < 1.0f) return;
    logged = 1;
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->id == 9)
            npc_diag("p108 red x=%.3f hp=%d max=%d", (double)e->x, e->hp,
                     e->maxhp);
        else if (e->id == 7)
            npc_diag("p108 e7 x=%.3f cores=%d hp0=%d hp1=%d max=%d",
                     (double)e->x, e->core_count, e->core_hp[0], e->core_hp[1],
                     e->maxhp);
        else if (e->id == 11)
            npc_diag("p108 spider x=%.3f variant=%d hop=%d", (double)e->x,
                     e->variant, e->spider_hop);
        else if (e->id == 14)
            npc_diag("p108 boss3 hp=%d max=%d", e->hp, e->maxhp);
    }
    for (int i = 0; i < G.nprops; i++) {
        Prop *p = &G.props[i];
        if (p->type == 5)
            npc_diag("p108 pop x=%.3f phase=%d t=%.2f", (double)p->x,
                     p->phase, (double)p->t);
    }
    npc_diag("p108 stage=%d popint=%d", G.stage_index,
             fake_popup_interval_frames());
}
#endif

#if UDONGE_PREVIEW == 100
/* Check the three liquid patches, the WhiteMon body spot, the dry slope and
 * the egg-pool liquid.  The probe does not set SuberuFlame itself. */
static void preview_p100_probe(void)
{
    static int phase = 0, last = -1;
    if (phase == 0 && G.time > 2.0f) {
        phase = 1;
        G.nenemies = 0;
        G.h_active = 0;
        G.down = 0;
        G.damage_t = 0;
        G.pstate = PS_STAND;
        G.px = 64.0f;
        G.py = -2.0f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.invuln = 99999;
        G.hp = 100;
        G.camx = 64.0f;
        G.camy = -2.5f;
        npc_diag("p100 liquid1 x64.0");
    }
    if (phase == 1 && G.time > 5.5f) {
        phase = 2;
        G.px = 70.426f;
        G.py = -6.0f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 70.4f;
        G.camy = -6.0f;
        npc_diag("p100 white mon body x70.426");
    }
    if (phase == 2 && G.time > 9.0f) {
        phase = 3;
        G.px = 69.0f;
        G.py = -6.0f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 69.0f;
        G.camy = -6.0f;
        npc_diag("p100 liquid2 x69.0");
    }
    if (phase == 3 && G.time > 12.5f) {
        phase = 4;
        G.px = 79.5f;
        G.py = -5.38f;
        G.pvx = 4.0f;
        G.pvy = 0.0f;
        G.on_ground = 1;
        G.suberu_t = 0;
        G.camx = 80.5f;
        G.camy = -5.0f;
        npc_diag("p100 liquid3 x79.5 run-in");
    }
    if (phase == 4 && G.time > 16.0f) {
        phase = 5;
        G.px = 75.0f;
        G.py = -6.0f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 75.0f;
        G.camy = -6.0f;
        npc_diag("p100 dry x75.0");
    }
    if (phase == 5 && G.time > 19.5f) {
        phase = 6;
        G.px = 46.8f;
        G.py = -13.0f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 46.8f;
        G.camy = -13.0f;
        npc_diag("p100 egg liquid x46.8");
    }
    if (phase == 6 && G.time > 23.0f) {
        phase = 7;
        G.px = 52.0f;
        G.py = -1.5f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 52.0f;
        G.camy = -1.5f;
        npc_diag("p100 egg slope x52.0");
    }
    if (phase == 7 && G.time > 26.5f) {
        phase = 8;
        G.px = 55.0f;
        G.py = -1.0f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 55.0f;
        G.camy = -1.0f;
        npc_diag("p100 egg slope x55.0");
    }
    if (phase == 8 && G.time > 30.0f) {
        phase = 9;
        G.px = 65.66f;
        G.py = -4.8f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 65.66f;
        G.camy = -4.8f;
        npc_diag("p100 cliff bottom x65.66");
    }
    if (phase == 9 && G.time > 33.5f) {
        phase = 10;
        G.px = 65.2f;
        G.py = -3.4f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 65.2f;
        G.camy = -3.4f;
        npc_diag("p100 lower one-way x65.2");
    }
    if (phase == 10 && G.time > 37.0f) {
        phase = 11;
        G.px = 65.66f;
        G.py = -3.4f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 65.66f;
        G.camy = -3.4f;
        npc_diag("p100 slope end x65.66");
    }
    if (phase == 11 && G.time > 40.5f) {
        phase = 12;
        G.px = 66.97f;
        G.py = 3.2f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 66.97f;
        G.camy = 3.2f;
        npc_diag("p100 upper ledge x66.97");
    }
    if (phase == 12 && G.time > 44.0f) {
        phase = 13;
        G.px = 70.0f;
        G.py = -3.6f;
        G.pvx = G.pvy = 0.0f;
        G.on_ground = 0;
        G.suberu_t = 0;
        G.camx = 70.0f;
        G.camy = -3.6f;
        npc_diag("p100 upper one-way x70.0");
    }

    int frame = (int)(G.time * 60.0f);
    if (frame != last && frame % 10 == 0) {
        last = frame;
        float feet = G.py - PL_HH;
        float floor = player_floor_top(G.px - PL_HW, G.px + PL_HW,
                                       feet, 0.04f, 0.60f);
        npc_diag("p100 t=%.2f ph=%d px=%.3f py=%.3f feet=%.3f floor=%.3f "
                 "pvx=%.2f sub=%d gnd=%d pst=%d trig=%d zam=%.2f",
                 (double)G.time, phase, (double)G.px, (double)G.py,
                 (double)feet, (double)floor, (double)G.pvx, G.suberu_t,
                 G.on_ground, G.pstate, stage2_liquid_trigger(),
                 (double)G.zamen_alpha);
    }
}
#endif

#if UDONGE_PREVIEW == 99
/* Force a mid-air kill so the authored State_Boss2_Down fall is visible. */
static void preview_p99_probe(void)
{
    static int killed = 0, last = -1;
    Enemy *b = NULL;
    for (int i = 0; i < G.nenemies; i++)
        if (G.enemies[i].boss) { b = &G.enemies[i]; break; }
    if (!killed && G.time > 2.0f && b) {
        killed = 1;
        b->active = 1;
        b->dead = 0;
        b->y = 3.0f;
        b->on_ground = 0;
        b->vy = 2.0f;
        player_attack_hit(b->x, b->y, 1.5f, 9999, 0);
        npc_diag("p99 kill boss y=%.3f state=%d hp=%d", (double)b->y,
                 G.boss_state, b->hp);
    }
    int frame = (int)(G.time * 60.0f);
    if (killed && b && frame != last && frame % 6 == 0) {
        last = frame;
        npc_diag("p99 t=%.2f boss y=%.3f vy=%.2f gnd=%d dead_t=%.2f "
                 "state=%d hp=%d", (double)G.time, (double)b->y,
                 (double)b->vy, b->on_ground, (double)G.boss_dead_t,
                 G.boss_state, b->hp);
    }
}
#endif

static void update_play(const Input *in, float dt)
{
#if UDONGE_PREVIEW == 78
    if (!p78_begin_frame()) return;
#endif
    G.time += dt;
    /* The four Stage 2 liquid areas are slippery in the Vita build (owner
     * request).  This is a deliberate Vita difference: PC starts SuberuFlame
     * only from WhiteMonBullet/WhiteMonBulletAir.  Re-arm while she stands on
     * one of the four areas so the slip does not expire there. */
    if (G.on_ground && stage2_liquid_trigger()) G.suberu_t = 420;
    /* One owner for the Suberi material: run its slope/friction step every
     * frame, before the state machine, so attacks, shots and damage keep the
     * same slide as walking.  player_suberu_move no longer calls it. */
    if (G.suberu_t > 0) player_suberu_friction(dt);
#if UDONGE_PREVIEW == 99
    preview_p99_probe();
#endif
#if UDONGE_PREVIEW == 100
    preview_p100_probe();
#endif
#if UDONGE_PREVIEW == 108
    preview_p108_probe();
#endif
#if UDONGE_PREVIEW == 107
    preview_p107_probe();
#endif
#if UDONGE_PREVIEW == 102
    preview_p102_probe();
#endif
#if UDONGE_PREVIEW == 103
    preview_p103_probe();
#endif
#if UDONGE_PREVIEW == 105
    preview_p105_probe();
#endif

    G.jump_event = in->jump_pressed;
    /* PlayerStateMachineBase.Update calls ExUpdate before the state update,
     * in every active state (including damage/down/get-up). */
    update_zamen_field();
#if UDONGE_PREVIEW == 98
    preview_p98_probe();
#endif
#if UDONGE_PREVIEW == 92
    preview_zamen_probe();
#endif
    /* The main enemy loop skips dead slots, but a defeated monster still
     * needs its break/collapse window to finish before it is culled. */
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->dead && e->death_t > 0.0f) {
            e->death_t -= dt;
            if (e->death_t < 0.0f) e->death_t = 0.0f;
        }
    }
    update_damage_numbers(dt);
    update_effects(dt);
#if UDONGE_PREVIEW == 20 || UDONGE_PREVIEW == 21 || UDONGE_PREVIEW == 22
    preview_script();
    if (G.state != ST_PLAY) return;
#endif
#if UDONGE_PREVIEW == 49 || UDONGE_PREVIEW == 50
    /* Hardware crash reproduction: hold fire in Stage 2 (49), and in the
     * Stage 1 boss room (50) end the fight at 2 s, wait out the authored
     * 4.4 s death sequence, then hold fire in the reopened arena. */
    Input pv = *in;
#if UDONGE_PREVIEW == 50
    if (G.boss_state != 3 && G.time > 2.0f) {
        G.boss_state = 3;
        G.boss_dead_t = 0.0f;
    }
    if (G.time > 7.5f) { pv.fire = 1; pv.fire_pressed = 1; }
#else
    if (G.time > 1.5f) { pv.fire = 1; pv.fire_pressed = 1; }
#endif
    in = &pv;
#endif
#if UDONGE_PREVIEW == 54
    /* Enemy-heavy frame-time probe: hold fire and keep shooting.  Damage is
     * ignored so the run cannot end in a capture CG (which draws one quad and
     * would report a meaningless 0.9 ms frame). */
    {
        Input pv = *in;
        G.invuln = 60;
        if (G.time > 1.0f) { pv.fire = 1; pv.fire_pressed = 1; }
        in = &pv;
    }
#endif
#if UDONGE_PREVIEW == 52
    /* Two real captures in one run: the Stage-2 spider's in-world capture
     * (escaped with the normal gauge input), then the red slime's H8 CG, whose
     * escape restores the stage through pack_stage_gl_reload().  Neither one
     * fakes the scene with start_h(11) any more: that stream is the spider's
     * GameOver CG. */
    {
        static int pv52 = 0, pv52_play;
        if (pv52 == 2) pv52_play++;
        if (pv52 == 0 && G.time > 2.0f && !G.h_active) {
            int best = -1;
            for (int i = 0; i < G.nenemies; i++) {
                if (G.enemies[i].id != 11 || G.enemies[i].dead) continue;
                best = i;
                break;
            }
            if (best >= 0) {
                Enemy *e = &G.enemies[best];
                G.hp = 0;
                G.down = 1;
                G.pstate = PS_DOWN;
                G.pstate_t = 0.0f;
                G.invuln = 0;
                G.damage_t = 0;
                G.saimin_t = 0;
                G.px = e->x;
                G.py = e->y + 1.0f;
                start_capture_for_enemy(best);
            }
            /* 9 = the capture never started; stop instead of retrying. */
            pv52 = G.h_active ? 1 : 9;
            npc_diag("p52 spider capture: active=%d world=%d id=%d enemy=%d",
                     G.h_active, G.h_world, G.h_id, best);
        }
        if (pv52 == 1 && !G.h_active) {
            pv52 = 2;
            pv52_play = 0;
            npc_diag("p52 after spider escape: state=%d loaded=%d ntex=%d",
                     G.state, G.loaded, G.stage.ntex);
        }
        if (pv52 == 2 && pv52_play == 30) {
            /* The in-world capture never touches the stage textures, so the
             * world is still complete after the escape. */
            pv52 = 3;
            npc_diag("p52 stage intact: state=%d loaded=%d ntex=%d",
                     G.state, G.loaded, G.stage.ntex);
        }
    }
#endif
#if UDONGE_PREVIEW == 60
    /* Spider walk + red-slime face QTE probe.  Put a real Stage-2 spider in
     * State_Spider_walk, log the clip/texture it selects for two seconds, then
     * start the in-world red engulf and mash left/right during H0. */
    {
        static int p60_phase, p60_tick, p60_spider;
        if (p60_phase == 0 && G.time > 1.0f) {
            int best = -1;
            for (int i = 0; i < G.nenemies; i++) {
                if (G.enemies[i].id == 11 && !G.enemies[i].dead) {
                    best = i;
                    break;
                }
            }
            if (best >= 0) {
                Enemy *e = &G.enemies[best];
                p60_spider = best;
                G.px = G.safe_x = e->x + 1.2f;
                G.py = G.safe_y = e->y;
                G.camx = G.px;
                G.camy = G.py;
                G.invuln = 600;
                /* Do not force the state: let State_Spider_wait's own
                 * PlayerSeach_Stay branch enter walk with the real AI. */
                e->wait_frames = 0;
                p60_phase = 1;
                p60_tick = 0;
                npc_diag("p60 spider start enemy=%d x=%.3f y=%.3f ground=%d",
                         best, (double)e->x, (double)e->y, e->on_ground);
            } else {
                p60_phase = 9;
                npc_diag("p60 no spider");
            }
        }
        if (p60_phase == 1) {
            p60_tick++;
            if (p60_tick % 6 == 0) {
                Enemy *e = &G.enemies[p60_spider];
                float at = e->anim_t;
                const char *clip = enemy_anim_clip(e, &at);
                int tex = -1;
                float w = 0.0f, h = 0.0f;
                int ok = enemy_frame(e, clip, at, &tex, &w, &h);
                npc_diag("p60 spider tick=%d ai=%d ground=%d walk=%d wait=%d "
                         "anim=%.3f clip=%s tex=%d ok=%d", p60_tick,
                         e->ai_state, e->on_ground, e->walk_frames,
                         e->wait_frames, (double)e->anim_t, clip, tex, ok);
            }
            if (p60_tick >= 300) {
                p60_phase = 2;
                npc_diag("p60 spider done");
            }
        }
        if (p60_phase == 2) {
            G.hp = G.maxhp;
            G.down = 0;
            G.pstate = PS_STAND;
            G.pstate_t = 0.0f;
            start_h(8);
            p60_phase = 3;
            npc_diag("p60 red start active=%d world=%d id=%d need=%d",
                     G.h_active, G.h_world, G.h_id, G.h_need);
        }
    }
#endif
#if UDONGE_PREVIEW == 55 || UDONGE_PREVIEW == 56 || UDONGE_PREVIEW == 57 || UDONGE_PREVIEW == 58 || UDONGE_PREVIEW == 59
    /* Capture-sequence probe: enter the real capture of one Stage-2 captor
     * (55 spider, 56 white creature, 57 boss 2, 58 red slime that survives,
     * 59 red slime that dies), never mash, and log the whole sequence through
     * to the game-over scene or back to play. */
    {
        static int started, logged_go;
        static int pv_id = UDONGE_PREVIEW == 55 ? 11 :
                           UDONGE_PREVIEW == 56 ? 10 :
                           UDONGE_PREVIEW == 57 ? 12 : 9;
        /* 58 runs the engulf with twice the maximum HP so the authored scene
         * finishes with HP left: that is the only way to reach the return arm
         * (ST_PLAY + pack_stage_gl_reload + sheet release) on the device. */
        int pv_die = (UDONGE_PREVIEW != 58);
        static int last_phase = -1;
        if (!started && G.time > 2.5f && !G.h_active) {
            int best = -1;
            for (int i = 0; i < G.nenemies; i++) {
                Enemy *e = &G.enemies[i];
                if (e->id != pv_id) continue;
                if (pv_id == 12) { e->active = 1; e->dead = 0; }
                if (e->dead) continue;
                best = i;
                break;
            }
            if (best >= 0) {
                Enemy *e = &G.enemies[best];
                /* The authored engulf drains one maxhp/6 hit, so HP 1 is what
                 * makes the scene end in the game over; 0 would be raised to
                 * 100 by start_h (G.h_hp = G.hp > 0 ? G.hp : 100). */
                G.hp = pv_die ? 1 : G.maxhp * 2;
                G.down = 1;
                G.pstate = PS_DOWN;
                G.pstate_t = 0.0f;
                G.down_presses = 0;
                G.invuln = 0;
                G.damage_t = 0;
                G.saimin_t = 0;
                G.px = e->x;
                G.py = e->y + 1.0f;
                if (pv_id == 9) {
                    /* Same path the ball takes: queue the engulf, which
                     * game_draw paints black and builds after the present. */
                    enemy_se("red_bullet_impact");
                    G.h_pending = enemy_capture_scene(9);
                } else {
                    start_capture_for_enemy(best);
                }
                started = 1;
                npc_diag("pv55 start id=%d enemy=%d active=%d world=%d h=%d hp=%d",
                         pv_id, best, G.h_active, G.h_world, G.h_id, G.hp);
            } else {
                npc_diag("pv55 no enemy id=%d", pv_id);
                started = 1;
            }
        }
        if (UDONGE_PREVIEW == 58 && started && !G.h_active) {
            static int done;
            if (!done) {
                int tex = -1;
                float w = 0, h = 0;
                int rok = player_frame("pl/red_H0", 0.0f, &tex, &w, &h, NULL);
                done = 1;
                npc_diag("pv58 survived: state=%d loaded=%d ntex=%d hp=%d"
                         " redh_ok=%d", G.state, G.loaded, G.stage.ntex, G.hp,
                         rok);
            }
        }
        /* Never fill the gauge: the run must reach the game over. */
        static Input c55;
        c55 = *in;
        c55.left = 0;
        c55.right = 0;
        in = &c55;
        (void)last_phase;
        (void)logged_go;
    }
#endif
#if UDONGE_PREVIEW == 109
    /* Boss 2 escape probe: boot the Stage 2 boss, start its real web capture,
     * force the escape gauge out, then trace the boss after the escape. */
    {
        static int p109_started;
        if (!p109_started && G.time > 2.0f && !G.h_active) {
            int best = -1;
            for (int i = 0; i < G.nenemies; i++) {
                Enemy *e = &G.enemies[i];
                if (e->id != 12) continue;
                e->active = 1;
                e->dead = 0;
                if (e->hp <= 0) e->hp = e->maxhp;
                best = i;
                break;
            }
            if (best >= 0) {
                Enemy *e = &G.enemies[best];
                /* Prove the duplicate guard on the running build: append a
                 * second boss slot, then dedupe it before the capture. */
                if (G.nenemies < MAX_ENEMIES) {
                    G.enemies[G.nenemies] = G.enemies[best];
                    G.enemies[G.nenemies].active = 1;
                    G.enemies[G.nenemies].dead = 0;
                    G.enemies[G.nenemies].boss = 1;
                    G.nenemies++;
                    int b0 = 0, b1 = 0;
                    for (int i = 0; i < G.nenemies; i++)
                        if (G.enemies[i].id == 12 && G.enemies[i].active) b0++;
                    stage_dedupe_boss12(G.stage_index);
                    for (int i = 0; i < G.nenemies; i++)
                        if (G.enemies[i].id == 12 && G.enemies[i].active) b1++;
                    npc_diag("p109 dedupe before=%d after=%d slots=%d",
                             b0, b1, G.nenemies);
                }
                G.boss_state = 2;
                G.boss_alive = 1;
                G.boss_enemy = best;
                G.hp = G.maxhp;
                G.down = 1;
                G.pstate = PS_DOWN;
                G.pstate_t = 0.0f;
                G.down_presses = 0;
                G.invuln = 0;
                G.damage_t = 0;
                G.saimin_t = 0;
                G.px = e->x;
                G.py = e->y + 1.0f;
                start_world_capture(best);
                int bosses = 0;
                for (int i = 0; i < G.nenemies; i++)
                    if (G.enemies[i].id == 12 && G.enemies[i].active)
                        bosses++;
                npc_diag("p109 start boss=%d bosses=%d active=%d hp=%d pos=%.2f,%.2f h=%d",
                         best, bosses, e->active, e->hp, (double)e->x, (double)e->y,
                         G.h_active);
            } else {
                npc_diag("p109 no boss");
            }
            p109_started = 1;
        }
        /* The reported sequence: escape, then shoot the boss once.  Put the
         * boss at 1 HP so the first post-escape shot is the killing shot and
         * the death timer/wall can be traced. */
        static int p109_shot;
        if (p109_started && !p109_shot && !G.h_active && G.time > 8.0f) {
            for (int i = 0; i < G.nenemies; i++) {
                Enemy *e = &G.enemies[i];
                if (e->id != 12 || !e->active) continue;
                e->hp = 1;
                spawn_bullet_ex(e->x, e->y, 0.0f, 0.0f, 1, 20, 0, 0.0f, -1);
                p109_shot = 1;
                npc_diag("p109 post-shot boss=%d boss_state=%d hp=%d pos=%.2f,%.2f",
                         i, G.boss_state, e->hp, (double)e->x, (double)e->y);
                break;
            }
        }
    }
#endif
#if UDONGE_PREVIEW == 53
    /* Camera probe: a one-shot self-check of the level5 geometry clamp plus a
     * two-second trace of the real camera.  The stick walk that used to drive
     * the camera across the level is gone while the stage pack's zero bounds
     * pin the player at its spawn (see docs/STAGE_2_AUDIT.md). */
    {
        preview_cam_selfcheck();
        /* Trace the real camera for the first two seconds: it glides from
         * level5's authored start and comes to rest against the start wall
         * (view edge one Offset inside the wall face).  The walk that used to
         * drive it cannot run while the stage pack's bounds read as zero
         * (the seam recovery pins the player at its spawn, see
         * docs/STAGE_2_AUDIT.md). */
        static int tick;
        tick++;
        if (tick % 15 == 0 && G.time < 2.0f)
            npc_diag("cam: t=%.2f px=%.3f py=%.3f camx=%.3f camy=%.3f",
                     (double)G.time, (double)G.px, (double)G.py,
                     (double)G.camx, (double)G.camy);
    }
#endif
    if (G.shake > 0) G.shake -= dt;
    if (G.toast_t > 0) G.toast_t -= dt;
    if (G.invuln > 0) G.invuln--;
    if (G.web_t > 0) G.web_t--;
    if (G.web_vis_t > 0) G.web_vis_t--;
    if (G.suberu_t > 0) G.suberu_t--;
    if (G.damage_t > 0) G.damage_t--;
    if (G.down_funbari > 0) G.down_funbari--;
    /* PlayerStateBase.ExUpdate: zamenImage is white while SuberuFlame or
     * ZamenDmgFlg is active, then DOFade(0, 3). */
    {
        int zamen_on = G.suberu_t > 0 ||
                       (G.stage_index == 1 && stage2_field_overlap());
        if (zamen_on) {
            G.zamen_alpha = 1.0f;
            G.zamen_fade_t = 0.0f;
        } else if (G.zamen_alpha > 0.0f) {
            /* DOFade uses DOTween's default Ease.OutQuad, not a linear
             * ramp: alpha = 1-(1-t/3)^2. */
            G.zamen_fade_t += dt;
            float k = 1.0f - G.zamen_fade_t / 3.0f;
            G.zamen_alpha = k > 0.0f ? k * k : 0.0f;
        }
    }
    if (G.flash_on) {
        G.flash_t += dt;
        if (G.flash_t >= 0.6f) {
            G.flash_t = 0.6f;
            G.flash_on = 0;
        }
    }
    if (G.flash_trig > 0.0f) G.flash_trig -= dt;
    if (G.fake_flash_on) {
        G.fake_flash_t += dt;
        if (G.fake_flash_t >= 0.6f) {
            G.fake_flash_t = 0.6f;
            G.fake_flash_on = 0;
        }
    }
    if (G.fake_flash_trig > 0.0f) G.fake_flash_trig -= dt;

    if (in->menu_pressed) {
        G.state = ST_PAUSE;
        G.sel = 0;
        G.prev_left = G.prev_right = 1;
        return;
    }

    if (G.stage_index >= 3 && G.boss_state == 0 && G.boss_has_trigger) {
        int hit = G.px + PL_HW > G.boss_trig_x - G.boss_trig_hw &&
                  G.px - PL_HW < G.boss_trig_x + G.boss_trig_hw &&
                  G.py + PL_HH > G.boss_trig_y - G.boss_trig_hh &&
                  G.py - PL_HH < G.boss_trig_y + G.boss_trig_hh;
        if (hit) start_boss_fight();
    }
    if ((G.stage_index == 4 || G.stage_index == 5) &&
        (G.boss_state == 1 || G.boss_state == 2) && G.boss_light_t < 1.5f)
        G.boss_light_t += dt;
    if (G.boss_state == 1) {
        G.boss_intro_t += dt;
        if (G.stage_index == 4) {
            /* stopInputAction only zeroes input; PlayerStateMachineBase keeps
             * advancing, so an ongoing shot/melee finishes and a run pose
             * returns to stand during the entrance. */
            update_player_cutscene(dt);
        } else if (G.stage_index >= 4) {
            /* Stage3Boss only stops input during the 1 s entrance;
             * Rigidbody2D gravity keeps running, so a jump-triggered entrance
             * falls to the floor instead of hanging in the air. */
            G.pvx = 0;
            G.pvy -= GRAVITY * dt;
            if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
            update_player_physics(dt);
        } else {
            G.pvx = G.pvy = 0;
            G.on_ground = 1;
        }
        if (G.stage_index == 4) {
            /* Stage2Boss's State_Boss2_Fall is live from the trigger; let it
             * drop to the arena floor during the 1 s entrance. */
            for (int i = 0; i < G.nenemies; i++) {
                Enemy *b = &G.enemies[i];
                if (b->boss && b->active) update_enemy(b, dt);
            }
            /* Bullets already in flight keep moving through the 1 s entrance;
             * PC only stops input, not the BulletCollect update. */
            update_bullets(dt);
        }
        if (G.stage_index == 3) {
            /* Boss登場EffectCol: seven 0.333 s bursts, then seven 0.15 s
             * bursts inside Boss登場爆発範囲 (1.8 x 1.8), then the long
             * explosion at the range centre. */
            Enemy *ib = NULL;
            for (int i = 0; i < G.nenemies; i++)
                if (G.enemies[i].boss) { ib = &G.enemies[i]; break; }
            if (ib) {
                while (G.boss_fx_step < 7 &&
                       G.boss_intro_t >= (float)(G.boss_fx_step + 1) * 0.333f) {
                    boss1_intro_explosion(
                        BOSS1_FX_X + effect_random01() * BOSS1_FX_SIZE -
                            BOSS1_FX_SIZE * 0.5f,
                        BOSS1_FX_Y + effect_random01() * BOSS1_FX_SIZE -
                            BOSS1_FX_SIZE * 0.5f);
                    /* Effect紫爆発 carries NSoundPlayView("Gus"). */
                    enemy_se("Gus");
                    G.boss_fx_step++;
                }
                while (G.boss_fx_step >= 7 && G.boss_fx_step < 14 &&
                       G.boss_intro_t >= 2.331f +
                           (float)(G.boss_fx_step - 6) * 0.15f) {
                    boss1_intro_explosion(
                        BOSS1_FX_X + effect_random01() * BOSS1_FX_SIZE -
                            BOSS1_FX_SIZE * 0.5f,
                        BOSS1_FX_Y + effect_random01() * BOSS1_FX_SIZE -
                            BOSS1_FX_SIZE * 0.5f);
                    enemy_se("Gus");
                    G.boss_fx_step++;
                }
                if (G.boss_fx_step == 14 && G.boss_intro_t >= BOSS1_SHOW_T) {
                    /* Effect紫長い爆発: full long explosion + Bom_Big. */
                    boss1_long_explosion(BOSS1_FX_X, BOSS1_FX_Y);
                    enemy_se("Bom_Big");
                    G.boss_fx_step = 15;
                }
            }
            /* SetActive(paths[0]) is the start of the visible introduction. */
            if (!G.boss_shown && G.boss_intro_t >= BOSS1_SHOW_T) {
                G.boss_shown = 1;
                for (int i = 0; i < G.nenemies; i++) {
                    if (G.enemies[i].boss) {
                        G.enemies[i].active = 1;
                        G.enemies[i].x = BOSS1_PATH[0][0];
                        G.enemies[i].y = BOSS1_PATH[0][1];
                        G.enemies[i].vx = G.enemies[i].vy = 0.0f;
                        G.enemies[i].on_ground = 1;
                        G.enemies[i].anim_t = 0;
                        G.enemies[i].ai_t = 0;
                        /* State_Boss1_Stand.OnEnter waits 100 frames before
                         * the first arm, then 400 between arms. */
                        G.enemies[i].spawn_cd = 100;
                    }
                }
            }
            if (G.boss_shown) {
                /* State_Boss1_Stand decrements its 100-frame arm timer while
                 * the introduction is still running. */
                for (int i = 0; i < G.nenemies; i++) {
                    Enemy *b = &G.enemies[i];
                    if (!b->boss || b->dead || !b->active) continue;
                    if (b->spawn_cd > 0) b->spawn_cd--;
                    if (b->spawn_cd <= 0) {
                        int arms = 0;
                        for (int j = 0; j < G.nenemies; j++)
                            if (!G.enemies[j].dead && G.enemies[j].id == 41) arms++;
                        if (arms < 4) boss1_spawn_arm(b, rand() & 1);
                        b->spawn_cd = 400;
                    }
                }
                /* Arms spawned during the intro are live actors in the PC
                 * scene; advance them (and their sine sweep) immediately. */
                for (int i = 0; i < G.nenemies; i++) {
                    Enemy *b = &G.enemies[i];
                    if (b->id == 41 && !b->dead && b->active)
                        update_enemy(b, dt);
                }
            }
            /* Stage1Boss starts ShakeLoop at the trigger and stops it at
             * attack_slow (3.881 s); the first 3.381 s before boss1View is
             * active must shake too. */
            if (G.boss_intro_t < BOSS1_SLOW_T &&
                fmodf(G.boss_intro_t, 0.25f) < dt) G.shake = 0.35f;
            if (!G.boss_se_played && G.boss_intro_t >= BOSS1_SLOW_T) {
                G.boss_se_played = 1;
                audio_play_se("Dragon_Attack_1");
            }
        }
        if (G.stage_index == 5) {
            /* Stage3Boss.Boss登場EffectCol: 1 s OutQuart move from the
             * authored scene position to BossInPostion. */
            float u = G.boss_intro_t;
            if (u > 1.0f) u = 1.0f;
            float ease = 1.0f - powf(1.0f - u, 4.0f);
            for (int i = 0; i < G.nenemies; i++) {
                if (!G.enemies[i].boss) continue;
                G.enemies[i].x = BOSS3_INTRO_X0 +
                                 (BOSS3_INTRO_X1 - BOSS3_INTRO_X0) * ease;
                G.enemies[i].y = BOSS3_INTRO_Y0 +
                                 (BOSS3_INTRO_Y1 - BOSS3_INTRO_Y0) * ease;
                /* BossCollect.View.PlayAnime("attack") is live during the
                 * fly-in; case 14 clamps e14/boss_3_attack at its last frame. */
                G.enemies[i].ai_t = 1.01f + G.boss_intro_t;
            }
        }
        float dur = (G.stage_index == 3) ? BOSS1_FIGHT_T : 1.0f;
        if (G.boss_intro_t >= dur) {
            G.boss_state = 2;
            G.boss_path_t = 0.0f;
            if (G.stage_index == 3) {
                for (int i = 0; i < G.nenemies; i++) {
                    if (G.enemies[i].boss) {
                        G.enemies[i].x = BOSS1_PATH[0][0];
                        G.enemies[i].y = BOSS1_PATH[0][1];
                        G.enemies[i].vx = G.enemies[i].vy = 0.0f;
                        G.enemies[i].on_ground = 1;
                        /* attack_slow returned to loop at 5.16433 s; the
                         * controller is this far into that loop at BossBtl. */
                        G.enemies[i].ai_t = BOSS1_AI_LEAD;
                    }
                }
            } else if (G.stage_index == 5) {
                for (int i = 0; i < G.nenemies; i++) {
                    if (G.enemies[i].boss) {
                        G.enemies[i].x = BOSS3_INTRO_X1;
                        G.enemies[i].y = BOSS3_INTRO_Y1;
                        G.enemies[i].phase = 0;
                        G.enemies[i].ai_t = 0.0f;
                        G.enemies[i].base_y = BOSS3_MOVE_YB;
                        G.enemies[i].move_phase = 1;
                        G.enemies[i].on_ground = 1;
                    }
                }
            }
            audio_restart_bgm("BossBtl");
        }
        update_camera(dt);
        return;
    }

    if (G.stage_index == 4 && G.boss_state == 3) {
        float prev = G.boss_dead_t;
        G.boss_dead_t += dt;
        Enemy *b = (G.boss_enemy >= 0 && G.boss_enemy < G.nenemies)
                       ? &G.enemies[G.boss_enemy] : NULL;
        /* State_Boss2_Down only disables bodyHitCollider and plays "N".  It
         * never stops Rigidbody2D, so the corpse must keep gravityScale 4
         * until OnGroundHit.  Re-check the walkway each frame first: a boss
         * killed during Jump/Fall can still carry on_ground from its last
         * floor query, which froze the corpse in mid-air. */
        if (b) {
            float foot = enemy_foot_offset(b);
            float top = enemy_floor_top_at(b, b->x, b->y - foot,
                                           0.0f, 100.0f);
            if (top > -10000.0f && b->y - foot > top + 0.002f)
                b->on_ground = 0;
            if (!b->on_ground) {
                enemy_gravity_g(b, dt, 39.24f);
                if (b->on_ground) b->vx = b->vy = 0.0f;
            }
        }
        /* Stage2Boss.BossEndEffect: pre-light at the kill, a second pre-light
         * and boss shake at 0.7 s, Dragon_Attack_1 + the big explosion at
         * 2.7 s, then 1.7 s of death animation before the wall opens and
         * ProCamera2D returns to the Player transform at 4.4 s. */
        if (prev < 0.7f && G.boss_dead_t >= 0.7f && b) {
            /* The corpse can still be falling at 0.7 s.  Put the second
             * pre-light on the body's current root, not on the killing-hit
             * point, so it does not hang in mid-air. */
            float fx = b->x;
            float fy = boss2_effect_y(b);
            G.boss_fx_x = fx;
            G.boss_fx_y = fy;
            boss1_prelight_explosion(fx, fy);
            enemy_se("Brake");
        }
        if (prev < 2.7f && G.boss_dead_t >= 2.7f) {
            audio_play_se("Dragon_Attack_1");
            if (b) {
                /* 死ぬ大爆発: Stage 2 instantiates the same prefab as Stage 1,
                 * so play all six authored child systems, not the generic
                 * two-particle stand-in.  The big explosion follows the body
                 * at 2.7 s; the old code reused the killing-hit point, which
                 * left the blast in mid-air when the boss died while falling. */
                float fx = b->x;
                float fy = boss2_effect_y(b);
                G.boss_fx_x = fx;
                G.boss_fx_y = fy;
                boss1_death_explosion(fx, fy);
                enemy_se("Bom_Big");
                /* Boss2View.PlayAnime("down") runs at this instant; the
                 * corpse holds the authored down pose for the remaining
                 * 1.7 s instead of fading with the generic enemy death. */
            }
        }
        if (G.boss_dead_t < 4.4f) {
            /* stopInputAction does not stop the player state machine.  An
             * attack started on the killing frame finishes, and gravity keeps
             * pulling a mid-air player down, during the 4.4 s sequence. */
            update_player_cutscene(dt);
            update_bullets(dt);
            update_camera(dt);
            return;
        }
        if (prev < 4.4f) {
            /* Only now does bossWallObj.SetActive(false) run. */
            for (int i = 0; i < G.nprops; i++) {
                if (G.props[i].type == 8) G.props[i].active = 0;
            }
        }
    }

    if (G.stage_index == 5 && G.boss_state == 3) {
        float prev = G.boss_dead_t;
        G.boss_dead_t += dt;
        Enemy *b = (G.boss_enemy >= 0 && G.boss_enemy < G.nenemies)
                       ? &G.enemies[G.boss_enemy] : NULL;
        if (b && !b->dead) {
            /* State_Boss3_Death.OnUpdate keeps damping the last rb2d
             * velocity until the view is released at 1.5 s. */
            b->vx *= 0.8f;
            b->vy *= 0.8f;
            b->x += b->vx * dt;
            b->y += b->vy * dt;
        }
        if (prev < 1.5f && G.boss_dead_t >= 1.5f) {
            /* State_Boss3_Death instantiates 死ぬ大爆発 at the boss position,
             * plays its authored Bom_Big and Dragon_Attack_1, releases the
             * boss, then BossEndEffect opens the arena wall. */
            if (b) {
                boss1_death_explosion(b->x, b->y);
                enemy_se("Bom_Big");
                b->dead = 1;
                b->active = 0;
            }
            enemy_se("Dragon_Attack_1");
            for (int i = 0; i < G.nprops; i++) {
                if (G.props[i].type == 8) G.props[i].active = 0;
            }
        }
        if (G.boss_dead_t < 1.5f) {
            /* playerCollect.StateMachineBase.stopInputAction = true */
            G.pvx = 0.0f;
            G.pvy -= GRAVITY * dt;
            if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
            update_player_physics(dt);
            update_camera(dt);
            return;
        }
    }

    if (G.stage_index == 3 && G.boss_state == 3) {
        float prev = G.boss_dead_t;
        G.boss_dead_t += dt;
        Enemy *b = (G.boss_enemy >= 0 && G.boss_enemy < G.nenemies)
                       ? &G.enemies[G.boss_enemy] : NULL;
        /* The authored controller's loop_end state (index 7) loops clip 0 and
         * has no exit transition; the boss stays on that restarted loop while
         * the corpse waits for the explosion. */
        if (b && !b->dead) b->anim_t += dt;
        if (prev < 0.7f && G.boss_dead_t >= 0.7f && b) {
            boss1_prelight_explosion(b->x, b->y);   /* 死ぬ前光 #2 */
            enemy_se("Brake");
        }
        if (prev < 2.7f && G.boss_dead_t >= 2.7f) {
            audio_play_se("Dragon_Attack_1");
            if (b) {
                /* 死ぬ大爆発: all six authored child systems (including the
                 * SmokeArcs birth sub-emitter) and its own
                 * NSoundPlayView("Bom_Big"), on top of Dragon_Attack_1. */
                boss1_death_explosion(b->x, b->y);
                enemy_se("Bom_Big");
                b->dead = 1;                        /* View released */
            }
        }
        if (G.boss_dead_t < 4.4f) {
            /* Stage1Boss.BossEndEffect sets stopInputAction but leaves the
             * Rigidbody2D simulating, so a boss killed while Udonge is
             * airborne falls and lands normally during the 4.4 s sequence.
             * Do not pin her to the ground or zero vertical velocity. */
            G.pvx = 0;
            G.pvy -= GRAVITY * dt;
            if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
            update_player_physics(dt);
            /* The cutscene stops input but not the player state machine.
             * PC State_Pl_AttackShotAir.OnGroundHitStay and
             * State_Pl_JumpAtk.OnGroundHitEnter both start State_PL_Stand on
             * contact, so an air-shot/jump-attack kill lands in the stand pose
             * instead of holding the airborne clip on the floor. */
            if (G.on_ground &&
                (G.pstate == PS_SHOT_AIR || G.pstate == PS_JUMP_ATK)) {
                G.pstate = PS_STAND;
                G.pstate_t = 0.0f;
            }
            update_camera(dt);
            return;
        }
        if (prev < 4.4f) {
            /* BossEndEffect ends after the 1.7 s aftermath, exactly 4.4 s
             * after the killing hit; only then does the arena wall open. */
            for (int i = 0; i < G.nprops; i++) {
                if (G.props[i].type == 8) G.props[i].active = 0;
            }
        }
    }

    if (G.down) {
        /* PC Stage3BossGimmick.Update has no player-state guard. */
        update_fake_boss_only(dt);
        /* A knockdown near a collision seam can drop the body out of the
         * world.  PC respawns it; never leave the down state falling forever
         * (that also replayed the mash/hit sounds). */
        if (G.py < G.stage.bounds[1] - 0.5f) {
            G.px = G.safe_x;
            G.py = G.safe_y + 0.2f;
            G.pvx = G.pvy = 0;
            settle_player_on_floor(2.0f, 0.05f);
            G.down = 0;
            G.down_enemy = -1;
            G.down_presses = 0;
            G.pstate = PS_STAND;
            G.invuln = 60;
            G.damage_t = 0;
            return;
        }
        update_down_state(in, dt);
        if (G.state != ST_PLAY) return;
        G.prev_left = in->left;
        G.prev_right = in->right;
        /* The player is frozen, but the world keeps running: enemies walk to
         * the body and bullets keep flying.  This is what makes a ranged
         * knockdown into a grab/H possible. */
        for (int i = 0; i < G.nenemies; i++) {
            if (G.enemies[i].dead) continue;
            update_enemy(&G.enemies[i], dt);
            if (G.state != ST_PLAY) return;
        }
        update_bullets(dt);
        if (G.state != ST_PLAY) return;
        /* Final overlap check for enemies that were already touching. */
        float pcx, pcy, phw, phh;
        player_body_box(&pcx, &pcy, &phw, &phh);
        for (int i = 0; i < G.nenemies; i++) {
            Enemy *e = &G.enemies[i];
            if (e->dead || !G.down) continue;
            if (enemy_body_contact_on(e) && enemy_body_enabled(e) &&
                enemy_body_hits_box(e, pcx, pcy, phw, phh)) {
                const EnemyStat *st = stat_for(e->id);
                player_damage(st ? st->atk : 10, e->x, e->gameover,
                              (int)(e - G.enemies), 1);
                break;
            }
        }
        return;
    }

    if (G.saimin_t > 0) {
        update_fake_boss_only(dt);
        update_saimin(in, dt);
        return;
    }

    if (G.pstate == PS_GETUP) {
        /* The chage clock must also run through the get-up freeze. */
        update_fake_boss_only(dt);
        G.getup_t -= dt;
        /* Keep gravity/collision during the get-up so a rescue in mid-air
         * lands instead of freezing for half a second. */
        G.pvy -= GRAVITY * dt;
        if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
        update_player_physics(dt);
        if (G.getup_t <= 0.0f) {
            G.pstate = PS_STAND;
            G.pstate_t = 0;

        }
        return;
    }

    if (G.pstate == PS_DAMAGE) {
        if (G.damage_t <= 0) {
            G.pstate = PS_STAND;
            G.pstate_t = 0;
        } else {
            G.pstate_t += dt;
            G.pvy -= GRAVITY * dt;
            if (G.pvy < -MAX_FALL) G.pvy = -MAX_FALL;
            update_player_physics(dt);
            update_fake_boss_only(dt);
            return;
        }
    }

    update_props(dt, 0);

    if (G.pstate == PS_SHOT_STAND || G.pstate == PS_SHOT_RUN ||
        G.pstate == PS_SHOT_AIR || G.pstate == PS_ATK1 ||
        G.pstate == PS_ATK2 || G.pstate == PS_JUMP_ATK) {
        if (in->jump_pressed && G.on_ground) {
            G.pvy = JUMP_VEL;
            G.on_ground = 0;
            G.jumps = 1;
            G.jump_frames = 1;
            G.pstate = PS_JUMP;
            G.pstate_t = 0;
            enemy_se("Jamp_01");
        } else {
            update_attack(in, dt);
        }
    } else {
        update_normal(in, dt);
    }

    /* Fell through a collision seam.  PC has no void damage: put the player
     * back on the last solid floor instead of bleeding HP and replaying the
     * hit/getup sounds every frame. */
    if (G.py < G.stage.bounds[1] - 0.5f) {
        G.px = G.safe_x;
        G.py = G.safe_y + 0.2f;
        G.pvx = G.pvy = 0;
        G.on_ground = 0;
        settle_player_on_floor(2.0f, 0.05f);
        G.invuln = 30;
        G.pstate = PS_STAND;
        G.pstate_t = 0;
    }
    if (G.on_ground && !G.down && G.pstate != PS_GETUP) {
        G.safe_t += dt;
        if (G.safe_t >= 0.25f) {
            G.safe_t = 0;
            /* Keep the feet, not the centre, on solid ground. */
            if (pack_aabb_solid_oneway(&G.stage, G.px - PL_HW,
                                       G.py - PL_HH - 0.03f,
                                       G.px + PL_HW, G.py - PL_HH, 0)) {
                G.safe_x = G.px;
                G.safe_y = G.py;
            }
        }
    } else {
        G.safe_t = 0;
    }

    update_player_physics(dt);
    update_bullets(dt);
    if (G.state != ST_PLAY) return;

    int alive = 0;
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (e->dead) continue;
        alive++;
        update_enemy(e, dt);
        if (G.state != ST_PLAY) return;
    }
    G.enemies_alive = alive;
    G.jump_event = 0;

    update_camera(dt);
#if UDONGE_PREVIEW == 78
    p78_check();
#endif

    /* clear / SceneMove */
    int is_boss = (G.stage_index >= 3);
    if (is_boss) {
        /* PC Stage*Boss walks to the SceneMove trigger after BossEndEffect;
         * the arena wall has been removed, so the trigger is reachable. */
        if (G.boss_state == 3 && player_touches_goal()) {
            if (!G.fade_state) {
                G.fade_pending = 6;
                G.fade_state = 1;
                G.fade_t = 0.0f;
                G.fade_dur = 0.5f;   /* GameSceneBase.moveCol FadeIn(0.5) */
            }
            return;
        }
    } else if (player_touches_goal()) {
        /* Every normal stage routes through SceneMoveView to its boss scene.
         * The boss scenes handle their own StageClear trigger above. */
        int boss = G.stage_index + 3;
        if (boss < 6) begin_scene_move(boss);
    }

    G.prev_left = in->left;
    G.prev_right = in->right;
}

static void update_option(const Input *in)
{
    int up = in->up && !G.opt_prev_up;
    int down = in->down && !G.opt_prev_down;
    int left = in->left && !G.opt_prev_left;
    int right = in->right && !G.opt_prev_right;
    G.opt_prev_up = in->up;
    G.opt_prev_down = in->down;
    G.opt_prev_left = in->left;
    G.opt_prev_right = in->right;

    /* Vita OptionSelectPhase: Circle cancels, Cross confirms. */
    if (in->back_pressed || in->menu_pressed) {
        leave_option();
        return;
    }

    if (up) { G.opt_sel = (G.opt_sel + 3) % 4; audio_play_se("N_Shot_S"); }
    if (down) { G.opt_sel = (G.opt_sel + 1) % 4; audio_play_se("N_Shot_S"); }

    /* The Audio header expands directly into BGM/SE on the PC screen, so the
     * two values are adjusted in place rather than on a separate page. */
    if ((left || right) && (G.opt_sel == 0 || G.opt_sel == 1)) {
        int d = right ? 1 : -1;
        if (G.opt_sel == 0) {
            G.bgm_volume += d;
            if (G.bgm_volume < 0) G.bgm_volume = 0;
            if (G.bgm_volume > 10) G.bgm_volume = 10;
        } else {
            G.se_volume += d;
            if (G.se_volume < 0) G.se_volume = 0;
            /* Full-scale effects clamp against the music above 5, so cap the
             * user setting where the mix still has clean headroom. */
            if (G.se_volume > 5) G.se_volume = 5;
        }
        audio_play_se("N_Shot_S");
        audio_apply_volumes();
        save_save();
    }

    /* Gallery : Unlock / Gallery : Lock is an action, not a two-value gauge.
     * Either horizontal direction or Cross flips it. */
    if (((left || right) && G.opt_sel == 2) ||
        ((in->jump_pressed || in->submit_pressed) && G.opt_sel == 2)) {
        G.gallery_unlock_all = !G.gallery_unlock_all;
        audio_play_se("N_Shot_S");
        save_save();
    }

    if (in->submit_pressed && G.opt_sel == 3) leave_option();
}

static const GalleryEntry GALLERY_TATIE = {
    "tatie", TATIE_MOTIONS,
    (int)(sizeof(TATIE_MOTIONS) / sizeof(TATIE_MOTIONS[0]))
};

static const GalleryEntry *gallery_entry_for(int idx)
{
    if (idx >= 0 && idx < GALLERY_MONSTER_COUNT) return &GALLERY_MONSTERS[idx];
    if (idx == GALLERY_MONSTER_COUNT + GALLERY_GAMEOVER_COUNT) return &GALLERY_TATIE;
    return NULL;
}

/* Hypnosis Mode is a gallery-only pose; it has no capture state machine. */
static int gallery_play_all_available(int idx)
{
    return idx >= 0 && idx < GALLERY_MONSTER_COUNT - 1;
}

static int gallery_scroll_max(const GalleryEntry *entry, int can_play_all)
{
    int content = entry->count + (can_play_all ? 1 : 0);
    int max = content - GALLERY_LIST_SLOTS;
    return max > 0 ? max : 0;
}

static void gallery_ensure_visible(const GalleryEntry *entry, int idx,
                                   int can_play_all)
{
    int max = gallery_scroll_max(entry, can_play_all);
    if (G.gallery_scroll < 0) G.gallery_scroll = 0;
    if (G.gallery_scroll > max) G.gallery_scroll = max;
    if (idx < G.gallery_scroll) G.gallery_scroll = idx;
    if (idx >= G.gallery_scroll + GALLERY_LIST_SLOTS)
        G.gallery_scroll = idx - GALLERY_LIST_SLOTS + 1;
    if (G.gallery_scroll < 0) G.gallery_scroll = 0;
    if (G.gallery_scroll > max) G.gallery_scroll = max;
}

/* L/R move through the item grid, wrapping across the category rows.  The
 * game-over tiles open scenes and OP/ED tiles open their own sequences, but
 * they are still valid stops on the PC select grid. */
static int gallery_cycle_item(int idx, int d)
{
    if (GALLERY_COUNT <= 0) return idx;
    int start = idx;
    for (int n = 0; n < GALLERY_COUNT; n++) {
        idx = (idx + d) % GALLERY_COUNT;
        if (idx < 0) idx += GALLERY_COUNT;
        if (gallery_available(idx)) return idx;
    }
    return start;
}

/* Number of instantiated buttons before idx in the same layout group. */
static int gallery_open_rank(int idx)
{
    int start = idx < GALLERY_MONSTER_COUNT ? 0 :
                (idx < GALLERY_MONSTER_COUNT + GALLERY_GAMEOVER_COUNT ?
                 GALLERY_MONSTER_COUNT :
                 GALLERY_MONSTER_COUNT + GALLERY_GAMEOVER_COUNT);
    int rank = 0;
    for (int j = start; j < idx; j++)
        if (gallery_available(j)) rank++;
    return rank;
}

/* SelectPhaseView's layout groups, converted to screen centres.  Buttons are
 * 66x66.  Locked GalleryBtnViews are never instantiated, so each parent
 * layout group closes the gap: only visible buttons take the 83.87 px step. */
static void gallery_button_pos(int idx, float *cx, float *cy)
{
    if (!gallery_available(idx)) {
        *cx = *cy = -10000.0f;
        return;
    }
    int rank = gallery_open_rank(idx);
    if (idx < GALLERY_MONSTER_COUNT) {
        *cx = 61.6f + (float)rank * GALLERY_BTN_STEP;
        *cy = 154.3f;
    } else if (idx < GALLERY_MONSTER_COUNT + GALLERY_GAMEOVER_COUNT) {
        int row = rank / 10;
        int col = rank % 10;
        *cx = (row == 0 ? 61.6f : 61.5f) +
              (float)col * GALLERY_BTN_STEP;
        *cy = row == 0 ? 272.3f : 353.6f;
    } else {
        *cx = 61.5f + (float)rank * GALLERY_BTN_STEP;
        *cy = 471.5f;
    }
}

/* Unity's automatic Selectable navigation picks the nearest selectable in the
 * pressed half-plane.  This is the same rule for the four category rows. */
static int gallery_nav(int idx, int dx, int dy)
{
    float x, y;
    gallery_button_pos(idx, &x, &y);
    int best = -1;
    float best_score = 1e9f;
    for (int j = 0; j < GALLERY_COUNT; j++) {
        if (j == idx || !gallery_available(j)) continue;
        float jx, jy;
        gallery_button_pos(j, &jx, &jy);
        float ddx = jx - x, ddy = jy - y;
        float along = dx ? ddx * (float)dx : ddy * (float)dy;
        if (along <= 2.0f) continue;
        float across = dx ? fabsf(ddy) : fabsf(ddx);
        float score = along + across * 2.0f;
        if (score < best_score) {
            best_score = score;
            best = j;
        }
    }
    return best;
}

/* Clear the full-size viewer before a scene fade starts.  Leaving
 * gallery_view set made the old sprite and its white ViewWin stay on top of
 * the fading gallery tiles, which looked like the selected icon ghosting
 * through the transition. */
static void gallery_hide_viewer(void)
{
    G.gallery_view = 0;
    G.gallery_kind = 0;
    G.gallery_lock = 0;
    free_gallery_anim();
}

static void gallery_close_viewer(void)
{
    gallery_hide_viewer();
    audio_play_bgm("Stage_1");
}

/* Opens one PC gallery slot.  Monsters and the character go through the
 * ViewWin list viewer; game-over entries actually enter the GameOver scene;
 * OP/ED open their full-screen sequences. */
static void open_gallery_item(int idx)
{
    if (idx < 0) idx = GALLERY_COUNT - 1;
    if (idx >= GALLERY_COUNT) idx = 0;
    if (!gallery_available(idx)) return;
    /* L/R and D-pad left/right cycle while ViewWin is already open.  Its
     * 0.25 s CanvasGroup fade belongs to opening the viewer from the select
     * grid; replaying it on every cycle exposed the grid underneath, which
     * flashed the whole icon sheet for a moment. */
    int from_viewer = G.gallery_view;

    if (idx >= GALLERY_MONSTER_COUNT &&
        idx < GALLERY_MONSTER_COUNT + GALLERY_GAMEOVER_COUNT) {
        int no = GALLERY_GAMEOVER_NO[idx - GALLERY_MONSTER_COUNT];
        G.gallery_gameover = 1;
        G.gallery_gameover_sel = idx;
        if (from_viewer) {
            /* Keep the running viewer (and its current drawing) under the
             * GameOverSceneCng cover.  Dropping to the grid here showed the
             * icon sheet for the whole one-second tile fade.  The loss scene
             * itself replaces this drawing once the cover is black. */
            G.gallery_view_t = GALLERY_VIEW_FADE;
        } else {
            G.gallery_sel = idx;
            G.gallery_view = 0;
            G.gallery_kind = 0;
        }
        begin_gameover_fade(no);
        return;
    }

    G.gallery_sel = idx;
    G.gallery_motion = 0;
    G.gallery_play_motion = 0;
    G.gallery_scroll = 0;
    G.gallery_all_focus = 0;
    G.gallery_play_all = 0;
    G.gallery_all_t = 0.0f;
    G.gallery_all_se_t = 0.0f;
    G.gallery_all_se_clip[0] = 0;
    G.gallery_anim_t = 0.0f;
    G.gallery_view_t = from_viewer ? GALLERY_VIEW_FADE : 0.0f;
    G.gallery_lock = 0;
    free_gallery_anim();

    const GalleryEntry *entry = gallery_entry_for(idx);
    if (entry) {
        G.gallery_kind = (idx < GALLERY_MONSTER_COUNT) ? 1 : 2;
        load_gallery_actor_pack(entry->pack);
        /* PC keeps the AnimatorObj scale between gallery entries.  Only the
         * scene's initial value is 100; coming back from x2 starts the next
         * drawing at x2 and at the -180 Y position.  Tatie's PhaseIn starts
         * at her own ViewWin position, then the common >101 override wins. */
        G.gallery_anim_y = G.gallery_scale > 101
            ? GALLERY_X2_Y
            : (G.gallery_kind == 2 ? GALLERY_TATIE_Y : GALLERY_MON_Y);
        G.gallery_view = 1;
        audio_play_bgm("Stage_1");
        return;
    }

    G.gallery_page = 0;
    G.gallery_kind = idx == 23 ? 3 : 4;
    G.gallery_view = 1;
    G.gallery_lock = 1;
    G.gallery_oped_stage = 0;
    G.gallery_oped_t = 0.0f;
    G.gallery_oped_fade_a = 1.0f;
    G.gallery_oped_all = 0;
    audio_play_bgm("0_Title");
    /* OP_EDSceneBase.In: FadeOut(1f) around the scene change. */
    G.fade_state = 2;
    G.fade_t = 0.0f;
    G.fade_dur = 1.0f;
}

static void gallery_select_exit(void)
{
    gallery_hide_viewer();
    /* PC's gallery is only reachable from StageSelect, so its cancel always
     * returns there.  This port also opens the same gallery from the title,
     * where Circle must return to that menu instead. */
    G.fade_pending = G.gallery_from_title ? 9 : 7;
    G.fade_state = 1;
    G.fade_t = 0.0f;
    G.fade_dur = 1.0f;
}

static const char *gallery_oped_text(void)
{
    if (G.gallery_kind == 3)
        return G.gallery_page ? G.story_text2 : G.story_text;
    return G.gallery_page < 3 ? G.ed_text[G.gallery_page] : "";
}

static int gallery_oped_pages(void)
{
    return G.gallery_kind == 3 ? 2 : 4;
}

static const OpedCursor *const GALLERY_OPED_CURSORS[6] = {
    OPED_CUR_OP_1, OPED_CUR_OP_2, OPED_CUR_ED_1,
    OPED_CUR_ED_2, OPED_CUR_ED_3, OPED_CUR_ED_4
};
static const int GALLERY_OPED_CURSOR_N[6] = {
    OPED_CUR_OP_1_N, OPED_CUR_OP_2_N, OPED_CUR_ED_1_N,
    OPED_CUR_ED_2_N, OPED_CUR_ED_3_N, OPED_CUR_ED_4_N
};

/* OPBasePhase's image tween: 0.5 s in, 1 s hold, 1 s dim to 0.6, then the
 * typewriter starts at exactly one character per three 60 Hz frames. */
static float gallery_oped_image_alpha(void)
{
    if (G.gallery_oped_stage == 0)
        return fminf(1.0f, G.gallery_oped_t / 0.5f);
    if (G.gallery_oped_stage == 1) {
        if (G.gallery_oped_t < 1.0f) return 1.0f;
        if (G.gallery_oped_t < 2.0f)
            return 1.0f - 0.4f * (G.gallery_oped_t - 1.0f);
        return 0.6f;
    }
    return G.gallery_oped_fade_a *
           fmaxf(0.0f, 1.0f - G.gallery_oped_t / 0.5f);
}

/* GallaryInView: the trigger is the BoxCollider2D on the sign itself, so it
 * travels with the 0.4-unit hop.  OnTriggerEnter2D starts DOMoveY(baseY+0.4,
 * 0.5) with DOTween's default OutQuad, looping forever as a yoyo; exit kills
 * it and tweens home in 0.2 s.  A re-enter starts a new tween from wherever the
 * sign currently is, and that new tween's yoyo returns to that same start. */
static int stage_gallery_sign_overlap(void)
{
    if (clear_count() <= 0) return 0;
    float player_l = G.select_px - 13.0f;
    float player_r = G.select_px + 13.0f;
    float player_t = G.select_py - 108.0f;
    float player_b = G.select_py;
    float sign_up = G.select_gallery_hop * PPU;
    return player_r >= STAGE_GALLERY_TRIG_L && player_l <= STAGE_GALLERY_TRIG_R &&
           player_b >= STAGE_GALLERY_TRIG_T - sign_up &&
           player_t <= STAGE_GALLERY_TRIG_B - sign_up;
}

static void stage_gallery_sign_update(float dt)
{
    int hit = stage_gallery_sign_overlap();
    if (hit) {
        if (G.select_gallery_hop_state != 1) {
            /* DOMoveY captures its start on creation.  Re-entering during the
             * 0.2 s return therefore restarts from the current height and the
             * new loop yoyos between that height and baseY+0.4. */
            G.select_gallery_hop_state = 1;
            G.select_gallery_hop_t = 0.0f;
            G.select_gallery_hop_lo = G.select_gallery_hop;
        } else {
            G.select_gallery_hop_t += dt;
        }
        float phase = fmodf(G.select_gallery_hop_t, 1.0f);
        if (phase < 0.0f) phase += 1.0f;
        float u = phase < 0.5f ? phase * 2.0f : (phase - 0.5f) * 2.0f;
        /* DOTween Yoyo rewinds the eased timeline, so the return half is
         * OutQuad(1-u), not 1-OutQuad(u).  This is the PC arc: the sign leaves
         * the top slowly and accelerates back down. */
        float eu = (phase < 0.5f) ? u : (1.0f - u);
        float e = 1.0f - (1.0f - eu) * (1.0f - eu);
        G.select_gallery_hop = G.select_gallery_hop_lo +
                                (0.4f - G.select_gallery_hop_lo) * e;
    } else if (G.select_gallery_hop_state == 1) {
        G.select_gallery_hop_state = 2;
        G.select_gallery_hop_t = 0.0f;
        G.select_gallery_return_from = G.select_gallery_hop;
    } else if (G.select_gallery_hop_state == 2) {
        G.select_gallery_hop_t += dt;
        float u = G.select_gallery_hop_t / 0.2f;
        if (u > 1.0f) u = 1.0f;
        float e = 1.0f - (1.0f - u) * (1.0f - u);
        G.select_gallery_hop = G.select_gallery_return_from * (1.0f - e);
        if (u >= 1.0f) {
            G.select_gallery_hop_state = 0;
            G.select_gallery_hop = 0.0f;
        }
    } else {
        G.select_gallery_hop_state = 0;
        G.select_gallery_hop = 0.0f;
    }
}

static void update_menus(const Input *in, float dt)
{
    if (G.state == ST_TITLE) {
        /* TitleSelectPhase: three items (Start, Gallery, Options), up -1
         * and down +1, wrapping 0..2.  Quitting is left to the PS button. */
        if (G.sel < 0 || G.sel > 2) G.sel = 0;
        int title_up = in->dpad_up || in->up;
        int title_down = in->dpad_down || in->down;
        if (title_up && !G.prev_left) { G.sel = (G.sel + 2) % 3; audio_play_se("N_Shot_S"); }
        if (title_down && !G.prev_right) { G.sel = (G.sel + 1) % 3; audio_play_se("N_Shot_S"); }
        G.prev_left = title_up;
        G.prev_right = title_down;
        /* Hidden PC extra: seven Right presses on GameStart unlocks stages 2
         * and 3 and sets ClearStageId=3. */
        if (G.sel == 0 && in->right && !G.title_prev_right &&
            !(G.cleared & (1 << 3)) && !(G.cleared & (1 << 4))) {
            G.all_open_count++;
            if (G.all_open_count >= 7) {
                G.cleared |= (1 << 3) | (1 << 4) | (1 << 5);
                G.op_seen = 1;
                G.ed_seen = 1;
                save_save();
                G.all_open_count = 0;
            }
        }
        G.title_prev_right = in->right;
        /* The PC title Timeline is still fading/sliding the menu in for its
         * first three seconds.  Ignore confirms until it has settled so an
         * eager press cannot start a mode during the effect. */
        if ((in->jump_pressed || in->submit_pressed) && G.title_anim >= 3.15f) {
            audio_play_se("N_Shot_S");
            if (G.sel == 0) {
                /* PC TitleSceneBase.GameStartCol starts the TileFade, then
                 * transitions to the prologue/stage select. */
                G.fade_pending = 1;
                G.fade_state = 1;
                G.fade_t = 0.0f;
                G.fade_dur = 1.0f;
            } else if (G.sel == 1) {
                /* Gallery is deliberately not tile-faded. */
                enter_gallery_ex(1);
            } else if (G.sel == 2) {
                G.opt_from_pause = 0;
                enter_option();
            }
        }
    } else if (G.state == ST_SELECT) {
        /* PC StageSelect is a walkable scene, not a menu: Udonge runs along
         * the stage row, double-jumps onto a stand, and X starts that stage.
         * The selected panel lowers by 7 px; starting lowers the whole stand
         * by 575 px and moves its labels off-screen. */
        if (G.select_transition) {
            G.select_anim_t += dt;
            G.prev_left = in->left;
            G.prev_right = in->right;
            if (G.select_anim_t >= 1.0f) {
                int idx = G.sel;
                G.select_transition = 0;
                G.select_anim_t = 0.0f;
                /* StageSelectBase sets the fade range to 1 before the scene
                 * transition, so the load itself is covered. */
                G.fade_state = 1;
                G.fade_t = 0.5f;
                G.fade_dur = 0.5f;
                load_stage(idx);
                if (G.state != ST_NO_DATA) {
                    G.state = ST_PLAY;
                    /* Stage1Base/2Base/3Base inherit GameSceneBase.In's
                     * FadeOut(0.5) reveal. */
                    G.fade_state = 2;
                    G.fade_t = 0.0f;
                    G.fade_dur = 0.5f;
                }
            }
            return;
        }

        /* PC navigation: L1/L2 is the close attack and Circle backs out to
         * the main menu.  Gallery has no button or top-of-screen shortcut:
         * after a clear the floor sign is a room the player walks into by
         * leaving the left edge, exactly as SceneMoveView.Gallary does. */
        if (in->back_pressed) {
            G.fade_pending = 3;
            G.fade_state = 1;
            G.fade_t = 0.0f;
            G.fade_dur = 0.5f;
            return;
        }

        float dir = 0.0f;
        if (in->left) dir -= 1.0f;
        if (in->right) dir += 1.0f;
        G.select_walking = dir != 0.0f;
        float walk_prev = G.select_walk_t;
        if (dir != 0.0f) {
            G.select_move_dir = dir < 0.0f ? -1 : 1;
            G.select_px += dir * RUN_SPEED * PPU_BASE * dt;
            G.select_walk_t += dt;
            /* GalleryOffHit's wall stops at the screen edge until the first
             * clear.  Once ClearStageId > 0 it is switched off and the moveScene
             * trigger is allowed to fire. */
            float min_px = clear_count() > 0 ? -260.0f : 15.0f;
            if (G.select_px < min_px) G.select_px = min_px;
            if (G.select_px > 850.0f) G.select_px = 850.0f;
        }

        /* Stage select is also a small practice room: L1/L2 swings the
         * close attack (including the attack1->attack2 combo and the airborne
         * jump attack), while R1/R2 fires the standing/running/air shot. */
        select_update_action(in, dt);
        select_update_shots(dt);

        /* PC StageSelect runs the normal player physics: one jump rises 61 px
         * and the second jump raises Udonge another 61 px, which is exactly
         * what the stands 103 px above the floor require.  Their EdgeCollider
         * has PlatformEffector2D, so it is solid only from above. */
        float prev_py = G.select_py;
        if (G.select_stand >= 0) {
            int si = G.select_stand;
            float edge = STAGE_EDGE_Y + 7.0f * G.select_mix[si];
            if (G.select_px >= STAGE_EDGE_L(si) - 12.0f &&
                G.select_px <= STAGE_EDGE_R(si) + 12.0f) {
                G.select_py = edge;
                G.select_vy = 0.0f;
                G.select_on_ground = 1;
                G.select_jumps = 0;
                G.select_jump_frames = 0;
            } else {
                G.select_stand = -1;
                G.select_on_ground = 0;
            }
        }

        /* On a stand X is the PC submit action; in the air it is the second
         * jump.  This keeps the on-screen PRESS X TO START prompt truthful. */
        if (in->jump_pressed && !select_action_active()) {
            if (G.select_stand >= 0 && unlocked(G.select_stand)) {
                G.select_anim_t = 0.0f;
                G.select_transition = 1;
                G.prev_left = in->left;
                G.prev_right = in->right;
                return;
            }
            if (G.select_on_ground) {
                G.select_vy = -JUMP_VEL * PPU_BASE;
                G.select_jumps = 1;
                G.select_jump_frames = 1;
                G.select_on_ground = 0;
                G.select_stand = -1;
                audio_play_se("Jamp_01");
            } else if (G.select_jumps < 2) {
                G.select_vy = -JUMP_VEL * PPU_BASE;
                G.select_jumps = 2;
                G.select_jump_frames = 1;
                audio_play_se("Jamp_01");
            }
        }
        /* PC holds Jump for ten physics frames; the GameSceneBase JumpDown
         * coroutine reapplies velocity.y=6 on every held frame.  A tap is the
         * short hop, a held press reaches the stand in one jump. */
        if (in->jump && G.select_jump_frames > 0 && G.select_jump_frames <= 10) {
            if (!G.select_on_ground) G.select_vy = -JUMP_VEL * PPU_BASE;
            G.select_jump_frames++;
            if (G.select_jump_frames > 10) G.select_jump_frames = 0;
        }
        if (!in->jump) G.select_jump_frames = 0;

        if (!G.select_on_ground) {
            float select_grav = (G.select_pstate == PS_SHOT_AIR) ?
                                GRAVITY * 0.2f : GRAVITY;
            G.select_vy += select_grav * PPU_BASE * dt;
            if (G.select_vy > MAX_FALL * PPU_BASE) G.select_vy = MAX_FALL * PPU_BASE;
            G.select_py += G.select_vy * dt;
            if (G.select_vy >= 0.0f) {
                int nland = available_stages();
                for (int i = 0; i < nland; i++) {
                    float edge = STAGE_EDGE_Y + 7.0f * G.select_mix[i];
                    if (G.select_px >= STAGE_EDGE_L(i) - 12.0f &&
                        G.select_px <= STAGE_EDGE_R(i) + 12.0f &&
                        prev_py <= edge && G.select_py >= edge) {
                        G.select_py = edge;
                        G.select_vy = 0.0f;
                        G.select_on_ground = 1;
                        G.select_jumps = 0;
                        G.select_jump_frames = 0;
                        G.select_stand = i;
                        break;
                    }
                }
            }
        }
        if (G.select_py >= STAGE_FLOOR_Y && G.select_vy >= 0.0f) {
            G.select_py = STAGE_FLOOR_Y;
            G.select_vy = 0.0f;
            G.select_on_ground = 1;
            G.select_jumps = 0;
            G.select_jump_frames = 0;
            G.select_stand = -1;
        }

        stage_gallery_sign_update(dt);

        /* SceneMoveView's Gallary trigger begins at screen x=-42 (world
         * x=-7.18 with its 1.77-wide box), well before the gallery sign
         * scrolls off.  GameSceneBase covers with the tile fade for 0.5 s,
         * then enters Gallary; the scene fades back in for 1 s. */
        if (clear_count() > 0 && G.select_px <= STAGE_GALLERY_WALK_X) {
            G.prev_left = in->left;
            G.prev_right = in->right;
            G.fade_pending = 13;
            G.fade_state = 1;
            G.fade_t = 0.0f;
            G.fade_dur = 0.5f;
            return;
        }

        /* PC Run clip carries PlaySe("Fot_Step") events at 0.25 s and
         * 0.583 s.  Trigger them on the same 8-frame/12 fps loop while
         * Udonge is actually running on the floor or a stand. */
        if (G.select_walking && G.select_on_ground) {
            float a = fmodf(walk_prev, STAGE_RUN_CLIP_SEC);
            float b = fmodf(G.select_walk_t, STAGE_RUN_CLIP_SEC);
            if (a < 0.25f && b >= 0.25f) audio_play_se("Fot_Step");
            if (a < 0.583f && b >= 0.583f) audio_play_se("Fot_Step");
        }

        int active = G.select_stand;
        G.sel = active;
        /* PC tween times: 1 s to light/lower a stand and show its prompt;
         * 0.5 s to dim/raise it again after leaving the trigger. */
        for (int i = 0; i < 3; i++) {
            float target = (i == active) ? 1.0f : 0.0f;
            float rate = target > 0.5f ? 1.0f : 2.0f;
            if (G.select_mix[i] < target) {
                G.select_mix[i] += rate * dt;
                if (G.select_mix[i] > target) G.select_mix[i] = target;
            } else if (G.select_mix[i] > target) {
                G.select_mix[i] -= rate * dt;
                if (G.select_mix[i] < target) G.select_mix[i] = target;
            }
        }
        G.prev_left = in->left;
        G.prev_right = in->right;
        if (in->menu_pressed) {
            /* Start keeps its old shortcut out to the title; Circle exits the
             * hub the same way.  Gallery has no button shortcut. */
            G.fade_pending = 3;
            G.fade_state = 1;
            G.fade_t = 0.0f;
            G.fade_dur = 0.5f;
            return;
        }

    }
}

/* PC TitleSceneBase.GameStartCol and GallarySceneBase use a one-second
 * TileFade.  This drives both halves; input is held until the reveal ends. */
static int update_fade(float dt)
{
    if (!G.fade_state) return 0;
    G.fade_t += dt;
    /* OP_EDSceneBase starts OPBasePhase at the same time as its 1 s reveal.
     * Advance the page fade/hold under the fade so the text is not delayed. */
    if (G.fade_state == 2 && G.state == ST_GALLERY && G.gallery_view &&
        (G.gallery_kind == 3 || G.gallery_kind == 4)) {
        G.gallery_oped_t += dt;
        if (G.gallery_oped_stage == 0 && G.gallery_oped_t >= 0.5f) {
            G.gallery_oped_stage = 1;
            G.gallery_oped_t = 0.0f;
        }
    }
    if (G.fade_state == 3) {
        /* PC GameOverSceneCng: FadeIn(1 s), then WaitForSeconds(1 s), then
         * transition.  Keep the screen black for that authored hold. */
        if (G.fade_t < G.fade_dur) return 1;
        int id = G.fade_gameover_id;
        G.fade_gameover_id = 0;
        G.fade_state = 0;
        G.fade_t = 0.0f;
        gameover_now(id);
        /* GameOverSceneBase.In calls FadeOut(0.5f) after the scene transition.
         * The gallery path should show that authored tile reveal too, including
         * when L/R cycles directly between loss scenes. */
        /* GameOverSceneBase.In calls FadeOut(0.5 s) for every loss scene,
         * not only when the gallery cycles to another image. */
        G.fade_state = 2;
        G.fade_t = 0.0f;
        G.fade_dur = 0.5f;
        return 1;
    }
    if (G.fade_t < G.fade_dur) return 1;

    if (G.fade_state == 1) {
        int pending = G.fade_pending;
        G.fade_pending = 0;
        G.fade_dur = 0.5f;
        if (pending == 1) {
            /* OP_EDSceneBase.In uses FadeOut(1f); StageSelectBase.In uses
             * the inherited 0.5 s reveal. */
            if (!G.op_seen && G.ui_story_ok && G.story_text[0]) {
                enter_story();
                G.fade_dur = 1.0f;
            } else {
                enter_stage_select();
            }
            G.fade_state = 2;
            G.fade_t = 0.0f;
        } else if (pending == 3) {
            /* Circle out of StageSelect mirrors Start: 0.5 s cover here,
             * then the title's 1 s reveal. */
            G.state = ST_TITLE;
            G.sel = 0;
            G.title_anim = 3.0f;
            title_music();
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 1.0f;
        } else if (pending == 4) {
            /* PC GameOverSceneCng waits one second on the finished cover
             * before it opens the result. */
            G.fade_state = 3;
            G.fade_t = 0.0f;
            G.fade_dur = 1.0f;
            return 1;
        } else if (pending == 13) {
            /* SceneMoveView.Gallary fires after the player walks off screen.
             * GameSceneBase has already covered the screen for 0.5 s, so
             * GallarySceneBase builds underneath it and starts its own 1 s
             * reveal.  Enter from Stage Select, so Circle backs out to the
             * hub rather than the title. */
            enter_gallery_ex(0);
        } else if (pending == 7) {
            /* GallarySelectPhase.ExitGallary and the pause menu's Stage
             * Select both build StageSelect under a one-second cover, then
             * reveal it. */
            enter_stage_select();
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 0.5f;
        } else if (pending == 14) {
            /* ClearBasePhase constructs StageSelect under the finished 0.5 s
             * cover; StageSelectBase.In then reveals it over its inherited
             * 0.5 s fade. */
            enter_stage_select();
            G.time = 0.0f;
            G.toast[0] = '\0';
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 0.5f;
        } else if (pending == 15) {
            /* Stage 3 clear: OP_ED is built under the 0.5 s cover, then its
             * own FadeOut(1) reveal. */
            enter_ending();
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 1.0f;
        } else if (pending == 16) {
            /* ED exit: title is built under the 1 s cover, then revealed. */
            G.ed_seen = 1;
            save_save();
            G.state = ST_TITLE;
            G.sel = 0;
            G.title_anim = 0.0f;
            G.time = 0;
            title_music();
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 1.0f;
        } else if (pending == 18) {
            /* OP exit: StageSelect is built under the 1 s cover, then its
             * inherited 0.5 s reveal. */
            G.op_seen = 1;
            save_save();
            enter_stage_select();
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 0.5f;
        } else if (pending == 9) {
            /* Title-menu gallery cancel: return to the same main menu, with
             * the Gallery row selected and input available immediately. */
            G.state = ST_TITLE;
            G.sel = 1;
            G.title_anim = 3.0f;
            title_music();
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 0.5f;
        } else if (pending == 8) {
            /* OPBasePhase's exitAction returns to the gallery select view;
             * keep the authored fade around the scene swap. */
            gallery_close_viewer();
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 1.0f; /* the returned Gallary scene's FadeOut(1) */
        } else if (pending == 11) {
            /* Game-over Continue: the new gameplay scene is built under the
             * finished one-second black cover, then revealed by its own
             * GameSceneBase FadeOut(0.5).  A boss death transitions to its
             * preceding stage, but PC keeps MasterLoader.ContinueStartPostion:
             * GameSceneBase.Apply restores the last save point when the
             * loaded scene matches ContinueSceneName.  Do not clear the
             * checkpoint here. */
            int st = G.gameover_stage;
            if (st >= 3) st -= 3;
            /* The loss CG stream is still resident here; it is no longer
             * needed once the Continue cover is fully black.  Close it before
             * the stage pack is opened, like the gallery hand-off does. */
            if (G.go_loaded) { pack_stream_close(&G.go_stage); G.go_loaded = 0; }
            /* The stage decode needs one 16 MiB block; release the actor banks
             * first, then rebuild them inside load_stage() before warm-up. */
            if (g_player_anim_loaded) {
                pack_free(&g_player_anim);
                g_player_anim_loaded = 0;
            }
            if (g_actors_loaded) {
                pack_free(&g_actors);
                g_actors_loaded = 0;
            }
            g_actors_trimmed = 1;
            g_reload_actors_after_load = 1;
            load_stage(st);
            if (G.state != ST_NO_DATA) {
                G.state = ST_PLAY;
                set_toast("");
                G.fade_state = 2;
                G.fade_t = 0.0f;
                G.fade_dur = 0.5f;
            } else {
                g_reload_actors_after_load = 0;
            }
        } else if (pending == 12) {
            /* Game-over "Back to the Stage Selection" uses the same 1 s
             * cover and BGM fade before the stage-select scene is built. */
            enter_stage_select();
            G.time = 0;
            G.toast[0] = '\0';
            G.fade_state = 2;
            G.fade_t = 0.0f;
            G.fade_dur = 0.5f;
        } else if (pending == 10) {
            /* L/R or D-pad left/right from a gallery game-over scene can
             * land on a monster/Tatie/OP/ED entry.  The game-over state is
             * covered by the TileFade before this runs, so rebuild the
             * gallery under black and reopen the requested item; its normal
             * one-second reveal stays in place. */
            int idx = G.gallery_gameover_sel;
            int scale = G.fade_gallery_scale;
            enter_gallery_ex(G.gallery_from_title);
            G.gallery_scale = scale;
            G.gallery_sel = idx;
            G.time = 0;
            open_gallery_item(idx);
            /* This rebuild happens under the black tile cover, so show the
             * requested viewer immediately instead of fading it in over the
             * select grid. */
            if (G.gallery_view) G.gallery_view_t = GALLERY_VIEW_FADE;
            return 1;
        } else if (pending == 6) {
            /* Boss SceneMove: GameSceneBase.moveCol covers for 0.5 s, then
             * the StageClear scene opens with its own 0.3 s fade. */
            enter_clear_screen();
            G.fade_state = 0;
            G.fade_t = 0.0f;
        } else if (pending == 5) {
            /* SceneMoveView transition: 0.5 s cover, then the new scene.
             * PlayerData is passed through the transition, so boss entry
             * keeps the HP the player had at the stage gate. */
            int hp = G.fade_carry_hp;
            int target = G.fade_stage_target;
            load_stage(target);
            if (G.state != ST_NO_DATA) {
                G.hp = hp;
                G.invuln = G.fade_carry_invuln;
                G.damage_t = G.fade_carry_damage;
                G.saimin_t = G.fade_carry_saimin;
                G.jumps = G.fade_carry_jumps;
                G.down_need = G.fade_carry_down_need;
                G.pvy = G.fade_carry_pvy;
                G.state = ST_PLAY;
                /* Stage1Boss.In FadeOut(0.01).  Only start the cover over a
                 * stage that actually loaded: on failure the popup must be
                 * visible, not hidden behind a black frame. */
                G.fade_state = 2;
                G.fade_t = 0.0f;
                G.fade_dur = 0.01f;
            }
        } else {
            G.fade_state = 0;
            G.fade_t = 0.0f;
        }
    } else {
        G.fade_state = 0;
        G.fade_t = 0.0f;
        G.fade_white = 0;
    }
    return 1;
}

/* GameUiView's BoxCollider2D: offset (-370.613, 0), size 216.712 x 538.183,
 * on the GameUIView RectTransform anchored at canvas (0.532, 0.5) + (-31, 0).
 * In the 960x540 ScreenSpaceCamera canvas that is screen x 0.751..217.463,
 * y 0.908..539.09.  The collider moves with the camera, so compare the
 * player's BodyCollider against these fixed screen bounds. */
#define HUD_TRIGGER_L 0.751f
#define HUD_TRIGGER_R 217.463f
#define HUD_TRIGGER_T 0.908f
#define HUD_TRIGGER_B 539.09f

static void update_hud_occlusion(float dt)
{
    float left = sx_of(G.px - PL_HW);
    float right = sx_of(G.px + PL_HW);
    float top = sy_of(G.py + PL_HH);
    float bottom = sy_of(G.py - PL_HH);
    int inside = right > HUD_TRIGGER_L && left < HUD_TRIGGER_R &&
                 bottom > HUD_TRIGGER_T && top < HUD_TRIGGER_B;
    if (inside != G.hud_trigger_inside) {
        G.hud_trigger_inside = inside;
        G.hud_fade_start = G.hud_canvas_alpha;
        G.hud_fade_target = inside ? 0.3f : 1.0f;
        G.hud_fade_t = 0.0f;
    }
    if (G.hud_fade_t < 1.0f) {
        G.hud_fade_t += dt;
        if (G.hud_fade_t > 1.0f) G.hud_fade_t = 1.0f;
        /* DOTween.To with no ease argument uses DOTween's default
         * Ease.OutQuad. */
        float u = G.hud_fade_t;
        float e = 1.0f - (1.0f - u) * (1.0f - u);
        G.hud_canvas_alpha = G.hud_fade_start +
                             (G.hud_fade_target - G.hud_fade_start) * e;
    }
}

static void update_intro(const Input *in, float dt);


int game_uses_wall_clock(void)
{
    return G.state == ST_GALLERY ||
           (G.state == ST_GAMEOVER && G.gallery_gameover);
}

void game_update(const Input *in, float dt)
{
    /* Gameplay keeps the 50 ms physics cap.  The gallery viewer and gallery
     * game-over CG are pure timelines and must follow wall time even when a
     * software renderer drops below 20 fps; otherwise the authored H5 loop
     * and its 0.92 s sound repeat get stretched. */
    int follow_wall = (G.state == ST_GALLERY) ||
                      (G.state == ST_GAMEOVER && G.gallery_gameover);
    if (!follow_wall && dt > 0.05f) dt = 0.05f;
    if (dt > 0.25f) dt = 0.25f;
    if (update_fade(dt)) return;
    if (G.muzzle_t > 0.0f) {
        G.muzzle_t -= dt;
        if (G.muzzle_t < 0.0f) G.muzzle_t = 0.0f;
    }
    if (G.state == ST_INTRO) {
        update_intro(in, dt);
        /* update_intro() lands on the title when the launch sequence ends.
         * With no data folder there is no title to show, so the missing-data
         * popup takes its place after the same splash and fade. */
        if (G.no_data && G.state == ST_TITLE) {
            G.state = ST_NO_DATA;
            audio_stop_bgm();
        }
        return;
    }
    if (G.state == ST_TITLE) G.title_anim += dt;
    if (G.state == ST_STORY) {
        update_story(in, dt);
        return;
    }
    if (G.state == ST_OPTION) {
        update_option(in);
        return;
    }
    if (G.state == ST_PLAY) {
        update_play(in, dt);
        if (G.state == ST_PLAY) update_hud_occlusion(dt);
        return;
    }
    if (G.state == ST_H) {
#if UDONGE_PREVIEW == 109
        {
            static int p109_tick;
            p109_tick++;
            if (G.h_active && p109_tick > 120) G.h_presses = G.h_need;
        }
#endif
#if UDONGE_PREVIEW == 60
        {
            static int tick;
            static Input m;
            tick++;
            m = *in;
            int side = (tick / 6) & 1;
            m.left = side && G.h_id == 8 && G.h_phase == 0;
            m.right = !side && G.h_id == 8 && G.h_phase == 0;
            m.mx = m.left ? -1.0f : (m.right ? 1.0f : 0.0f);
            in = &m;
        }
#endif
#if UDONGE_PREVIEW == 52
        /* The escape has to be injected here: update_play() does not run in
         * ST_H, so its preview block cannot mash the gauge.  Alternate
         * left/right edges, then force the full gauge so the capture always
         * ends (end_h_rescue -> pack_stage_gl_reload). */
        {
            static int tick;
            static Input m;
            tick++;
            m = *in;
            int side = (tick / 6) & 1;
            m.left = side;
            m.right = !side;
            m.mx = side ? -1.0f : 1.0f;
            if (tick > 360) G.h_presses = G.h_need;
            in = &m;
        }
#endif
        update_h(in, dt);
#if UDONGE_PREVIEW == 60
        {
            static int hlog, hdone, face_logged;
            if (G.h_active) {
                if (hlog++ % 15 == 0)
                    npc_diag("p60 red t=%.3f phase=%d presses=%d/%d hp=%d "
                             "active=%d", (double)G.h_t, G.h_phase,
                             G.h_presses, G.h_need, G.hp, G.h_active);
                if (G.h_phase > 0 && !face_logged) {
                    face_logged = 1;
                    npc_diag("p60 face ended pressed=%d/%d", G.h_presses,
                             G.h_need);
                }
            } else if (!hdone) {
                hdone = 1;
                npc_diag("p60 red escaped state=%d hp=%d invuln=%d "
                         "damage=%d pstate=%d", G.state, G.hp, G.invuln,
                         G.damage_t, G.pstate);
            }
        }
#endif
        return;
    }
    if (G.state == ST_PAUSE) {
        /* Approved Vita Start menu: navigate with Up/Down, accept with Cross,
         * and return to play with Start or Circle. */
        if (in->up && !G.prev_left) { G.sel = (G.sel + PAUSE_ROW_COUNT - 1) % PAUSE_ROW_COUNT; audio_play_se("N_Shot_S"); }
        if (in->down && !G.prev_right) { G.sel = (G.sel + 1) % PAUSE_ROW_COUNT; audio_play_se("N_Shot_S"); }
        G.prev_left = in->up;
        G.prev_right = in->down;
        if (in->menu_pressed || in->back_pressed) { G.state = ST_PLAY; return; }
        if (in->jump_pressed) {
            audio_play_se("N_Shot_S");
            if (G.sel == PAUSE_OPTIONS) { G.opt_from_pause = 1; enter_option(); }
            else if (G.sel == PAUSE_STAGE_SELECT) {
                /* PC SelectPhase: FadeIn(1) cover, then StageSelect's
                 * inherited FadeOut(0.5) reveal. */
                G.fade_pending = 7;
                G.fade_state = 1;
                G.fade_t = 0.0f;
                G.fade_dur = 1.0f;
            }
            else if (G.sel == PAUSE_RESTART) {
                /* A deliberate retry starts the current level from its real
                 * spawn, not from a mid-stage checkpoint. */
                G.checkpoint_valid = 0;
                g_reuse_stage_on_load = 1;
                load_stage(G.stage_index);
                if (G.state != ST_NO_DATA) {
                    G.state = ST_PLAY;

                }
            } else if (G.sel == PAUSE_EXIT) {
                /* Leave play through the same teardown as every other exit:
                 * the six NPC banks and the stage pack must be released, and
                 * the title needs its menu art and actor pack back. */
                release_stage_art();
                restore_ui_after_stage();
                reload_actor_pack();
                G.state = ST_TITLE;
                G.sel = 0;
                G.title_anim = 3.0f;
                audio_play_bgm("0_Title");
            } else {
                G.state = ST_PLAY;
            }
        }
        return;
    }
    if (G.state == ST_CLEAR) {
        G.time += dt;
        if (G.clear_reveal_t > 0.0f) {
            G.clear_reveal_t -= dt;
            if (G.clear_reveal_t < 0.0f) G.clear_reveal_t = 0.0f;
        }
        /* StageClear's GalleryLayout track ends with the GallaryOpenEffectSet
         * signal at 2.75 s. */
        if (!G.clear_fx_done && G.time >= 2.75f) {
            G.clear_fx_done = 1;
            G.clear_fx_t = 0.0f;
            audio_play_se("ItemGet");
        }
        if (G.clear_fx_done && G.clear_fx_t < 4.5f) G.clear_fx_t += dt;
        /* The TimeLineEnd signal at 4.0 s installs the UI.Submit handler. */
        if ((in->jump_pressed || in->submit_pressed) && G.time > 4.0f) {
            if (G.clear_stage >= 3 && !G.ed_seen) {
                /* PC ClearBasePhase: BGM.Stop(0.5), FadeIn(0.5), then the
                 * OP_ED scene's own 1 s FadeOut. */
                audio_fade_bgm(0.5f);
                G.fade_pending = 15;
                G.fade_state = 1;
                G.fade_t = 0.0f;
                G.fade_dur = 0.5f;
            } else {
                /* ClearBasePhase stops the BGM with a 0.5 s fade and covers
                 * the scene with FadeIn(0.5) before constructing StageSelect.
                 * StageSelectBase.In then performs its own 0.5 s reveal. */
                audio_fade_bgm(0.5f);
                G.fade_pending = 14;
                G.fade_state = 1;
                G.fade_t = 0.0f;
                G.fade_dur = 0.5f;
            }
        }
        return;
    }
    if (G.state == ST_ENDING) {
        G.ending_t += dt;
        int ti = 2 + (G.ending_page < 4 ? G.ending_page : 3);
        int n = GALLERY_OPED_CURSOR_N[ti];
        int shown = oped_typewriter(G.ending_t, n);
        if (G.ed_lock) {
            if (!in->jump_pressed) G.ed_lock = 0;
            return;
        }
        if (!in->jump_pressed && !in->submit_pressed) return;
        if (shown < n) {
            G.ending_t = 1.0f + (float)n / 20.0f + 0.1f;
            return;
        }
        if (G.ending_page < 3) {
            G.ending_page++;
            G.ending_t = 0;
            G.ed_lock = 1;
            return;
        }
        /* ClearBasePhase ED exit: FadeIn(1) cover, then the title's
         * FadeOut(1) reveal. */
        G.fade_pending = 16;
        G.fade_state = 1;
        G.fade_t = 0.0f;
        G.fade_dur = 1.0f;
        return;
    }
    if (G.state == ST_GALLERY) {
        if (G.gallery_view) {
            if (G.gallery_kind == 3 || G.gallery_kind == 4) {
                /* OP_EDSceneBase's OPBasePhase.  Submit only acts after the
                 * text has started; it completes the page, then advances. */
                G.gallery_oped_t += dt;
                /* Preserve the approved OP/ED back behavior: Circle from a
                 * title-opened OP/ED returns straight to the title; from the
                 * hub it closes to the grid first. */
                if (in->back_pressed || in->menu_pressed) {
                    if (in->back_pressed && G.gallery_from_title) {
                        gallery_select_exit();
                        return;
                    }
                    gallery_hide_viewer();
                    G.fade_pending = 8;
                    G.fade_state = 1;
                    G.fade_t = 0.0f;
                    G.fade_dur = 1.0f;
                    return;
                }
                /* The OP/ED entries are gallery items too: D-pad left/right
                 * (and the L/R aliases) cycles away from them into the same
                 * viewer used by the image entries. */
                if ((in->left && !G.prev_left) ||
                    (in->right && !G.prev_right) ||
                    in->shoulder_l_pressed || in->shoulder_r_pressed) {
                    int dir = in->shoulder_l_pressed ? -1 :
                              in->shoulder_r_pressed ? 1 :
                              (in->left ? -1 : 1);
                    int ni = gallery_cycle_item(G.gallery_sel, dir);
                    if (ni != G.gallery_sel) {
                        G.prev_left = in->left;
                        G.prev_right = in->right;
                        open_gallery_item(ni);
                        return;
                    }
                }
                /* Track the D-pad edges every frame, like the grid and viewer
                 * branches: this one returns early for the lock, fade and
                 * typewriter stages, so a press otherwise left prev_left/
                 * prev_right at 1 and the next press was ignored.  L/R are
                 * edge presses from the input layer and never latch. */
                G.prev_left = in->left;
                G.prev_right = in->right;
                if (G.gallery_lock) {
                    if (!in->submit_pressed) G.gallery_lock = 0;
                    return;
                }
                if (G.gallery_oped_stage == 0) {
                    if (G.gallery_oped_t >= 0.5f) {
                        G.gallery_oped_stage = 1;
                        G.gallery_oped_t = 0.0f;
                    }
                    return;
                }
                if (G.gallery_oped_stage == 1) {
                    const char *text = gallery_oped_text();
                    int n = (int)strlen(text);
                    int started = G.gallery_oped_t >= 1.0f;
                    int shown = G.gallery_oped_all ? n :
                                (started ? 1 + (int)((G.gallery_oped_t - 1.0f) / 0.05f) : 0);
                    if (shown > n) shown = n;
                    if (!started) return;
                    if (!in->submit_pressed) return;
                    if (shown < n) {
                        G.gallery_oped_all = 1;
                        return;
                    }
                    if (G.gallery_page >= gallery_oped_pages() - 1) {
                        gallery_hide_viewer();
                        G.fade_pending = 8;
                        G.fade_state = 1;
                        G.fade_t = 0.0f;
                        G.fade_dur = 1.0f;
                        return;
                    }
                    G.gallery_oped_fade_a = gallery_oped_image_alpha();
                    G.gallery_oped_stage = 2;
                    G.gallery_oped_t = 0.0f;
                    return;
                }
                if (G.gallery_oped_stage == 2 && G.gallery_oped_t >= 0.5f) {
                    G.gallery_page++;
                    G.gallery_oped_stage = 0;
                    G.gallery_oped_t = 0.0f;
                    G.gallery_oped_all = 0;
                    G.gallery_lock = 0;
                }
                return;
            }

            float se_prev = G.gallery_anim_t;
            float all_prev = G.gallery_all_t;
            G.gallery_anim_t += dt;
            G.gallery_all_t += dt;
            G.gallery_view_t += dt;
            /* Cross confirms in the viewer, so Circle (Back) or Start closes
             * the viewer back to the icon grid instead of exiting the whole
             * gallery.  The grid's Circle then returns to the origin. */
            if (in->menu_pressed || in->back_pressed) {
                gallery_close_viewer();
                return;
            }
            const GalleryEntry *entry = gallery_entry_for(G.gallery_sel);
            if (!entry) {
                gallery_close_viewer();
                return;
            }
            /* Square toggles the PC SizeX1Btn/SizeX2Btn pair.  The D-pad
             * belongs to the item list: Left/Right cycle gallery items exactly
             * like L/R, and Up/Down move the Select Motion highlight (Up from
             * row 0 reaches Play All). */
            if (in->square_pressed) {
                G.gallery_scale = G.gallery_scale == 200 ? 100 : 200;
                G.gallery_anim_y = G.gallery_scale == 200
                    ? GALLERY_X2_Y
                    : (G.gallery_kind == 2 ? GALLERY_TATIE_Y : GALLERY_MON_Y);
            }
            if (in->shoulder_l_pressed || in->shoulder_r_pressed ||
                (in->left && !G.prev_left) ||
                (in->right && !G.prev_right)) {
                int dir = in->shoulder_l_pressed ? -1 :
                          in->shoulder_r_pressed ? 1 :
                          (in->left ? -1 : 1);
                int ni = gallery_cycle_item(G.gallery_sel, dir);
                if (ni != G.gallery_sel) {
                    G.prev_left = in->left;
                    G.prev_right = in->right;
                    open_gallery_item(ni);
                    return;
                }
            }
            int moved = 0;
            int can_play_all = gallery_play_all_available(G.gallery_sel);
            if (in->triangle_pressed && can_play_all) {
                if (G.gallery_play_all) {
                    /* Triangle again returns to the monster's idle pose. */
                    G.gallery_play_all = 0;
                    G.gallery_all_focus = 0;
                    G.gallery_motion = 0;
                    G.gallery_play_motion = 0;
                    G.gallery_all_t = 0.0f;
                    G.gallery_all_se_t = 0.0f;
                    G.gallery_all_se_clip[0] = 0;
                } else {
                    G.gallery_play_all = 1;
                    G.gallery_all_t = 0.0f;
                    G.gallery_all_se_t = 0.0f;
                    G.gallery_all_se_clip[0] = 0;
                }
                moved = 1;
            }
            if (G.gallery_all_focus) {
                /* Play All is the full-width button below the last row. */
                if (in->up && !G.prev_all_open) {
                    G.gallery_all_focus = 0;
                    G.gallery_motion = entry->count - 1;
                    gallery_ensure_visible(entry, G.gallery_motion, can_play_all);
                }
                if (in->submit_pressed) {
                    G.gallery_play_all = 1;
                    G.gallery_all_t = 0.0f;
                    G.gallery_all_se_t = 0.0f;
                    G.gallery_all_se_clip[0] = 0;
                    moved = 1;
                    gallery_ensure_visible(entry, entry->count, can_play_all);
                }
            } else {
                /* Rows: explicit Up/Down navigation; only onClick plays, so
                 * moving the highlight leaves the running state alone. */
                if (in->up && !G.prev_all_open && G.gallery_motion > 0)
                    G.gallery_motion--;
                if (in->down && !G.title_prev_right) {
                    if (G.gallery_motion < entry->count - 1)
                        G.gallery_motion++;
                    else if (can_play_all)
                        G.gallery_all_focus = 1;
                }
                if (in->submit_pressed) {
                    G.gallery_play_motion = G.gallery_motion;
                    G.gallery_play_all = 0;
                    moved = 1;
                }
                gallery_ensure_visible(entry,
                    G.gallery_all_focus ? entry->count : G.gallery_motion,
                    can_play_all);
            }
            if (moved) {
                G.gallery_anim_t = 0.0f;
                se_prev = 0.0f;
            }
            if (G.gallery_motion < 0) G.gallery_motion = 0;
            if (G.gallery_motion >= entry->count) G.gallery_motion = entry->count - 1;
            if (G.gallery_play_motion < 0) G.gallery_play_motion = 0;
            if (G.gallery_play_motion >= entry->count)
                G.gallery_play_motion = entry->count - 1;
            if (G.gallery_play_all && can_play_all) {
                gallery_all_se_tick(G.gallery_sel, all_prev, G.gallery_all_t,
                                    G.gallery_all_se_clip,
                                    sizeof(G.gallery_all_se_clip),
                                    &G.gallery_all_se_t);
            } else {
                G.gallery_play_all = 0;
                gallery_motion_se_tick(&entry->motions[G.gallery_play_motion],
                                       se_prev, G.gallery_anim_t);
            }
            G.prev_left = in->left;
            G.prev_right = in->right;
            G.prev_all_open = in->up;
            G.title_prev_right = in->down;
            return;
        }

        int nav = -1;
        if (in->up && !G.prev_all_open) nav = gallery_nav(G.gallery_sel, 0, -1);
        if (in->down && !G.title_prev_right) nav = gallery_nav(G.gallery_sel, 0, 1);
        /* Requested gallery control: D-pad left/right cycles every available
         * gallery item directly, including across row ends. */
        if (in->left && !G.prev_left)
            nav = gallery_cycle_item(G.gallery_sel, -1);
        if (in->right && !G.prev_right)
            nav = gallery_cycle_item(G.gallery_sel, 1);
        /* Keep L/R as the same shortcut for the Vita viewer. */
        if (in->shoulder_l_pressed) nav = gallery_cycle_item(G.gallery_sel, -1);
        if (in->shoulder_r_pressed) nav = gallery_cycle_item(G.gallery_sel, 1);
        if (nav >= 0) G.gallery_sel = nav;
        G.prev_left = in->left;
        G.prev_right = in->right;
        G.prev_all_open = in->up;
        G.title_prev_right = in->down;
        if (in->submit_pressed) {
            open_gallery_item(G.gallery_sel);
            return;
        }
        if (in->menu_pressed || in->back_pressed) gallery_select_exit();
        return;
    }
    if (G.state == ST_GAMEOVER) {
        float prev_time = G.time;
        G.time += dt;
        gameover_se_tick(prev_time, G.time);
        if (G.gallery_gameover) {
            /* GameOverSceneBase gets one option in this path: go back to the
             * same gallery button, with the gallery's Stage_1 music.  Circle
             * cancels back there too. */
            if (G.time > 0.5f) {
                /* The gallery viewer already cycles every available entry
                 * with L/R and D-pad left/right.  Keep that exact order while
                 * a loss scene is open: a game-over target gets the authored
                 * GameOverSceneCng TileFade, while a viewer/OP/ED target is
                 * rebuilt under the same tile cover and then revealed. */
                int dir = 0;
                if (in->left && !G.prev_left) dir = -1;
                else if (in->right && !G.prev_right) dir = 1;
                if (in->shoulder_l_pressed) dir = -1;
                if (in->shoulder_r_pressed) dir = 1;
                if (dir != 0) {
                    int ni = gallery_cycle_item(G.gallery_gameover_sel, dir);
                    if (ni != G.gallery_gameover_sel) {
                        G.gallery_gameover_sel = ni;
                        G.gallery_sel = ni;
                        if (ni >= GALLERY_MONSTER_COUNT &&
                            ni < GALLERY_MONSTER_COUNT +
                                 GALLERY_GAMEOVER_COUNT) {
                            int no = GALLERY_GAMEOVER_NO[
                                ni - GALLERY_MONSTER_COUNT];
                            G.prev_left = in->left;
                            G.prev_right = in->right;
                            begin_gameover_fade(no);
                        } else {
                            G.prev_left = in->left;
                            G.prev_right = in->right;
                            G.fade_gallery_scale = G.gallery_scale;
                            G.fade_pending = 10;
                            G.fade_state = 1;
                            G.fade_t = 0.0f;
                            G.fade_dur = 1.0f;
                        }
                        return;
                    }
                }
                if (in->submit_pressed || in->jump_pressed ||
                    in->back_pressed) {
                    int idx = G.gallery_gameover_sel;
                    if (G.go_loaded) { pack_stream_close(&G.go_stage); G.go_loaded = 0; }
                    if (G.h_loaded) { pack_stream_close(&G.hstage); G.h_loaded = 0; }
                    G.gallery_gameover = 0;
                    enter_gallery_ex(G.gallery_from_title);
                    G.gallery_sel = idx;
                    G.time = 0;
                }
            }
            G.prev_left = in->left;
            G.prev_right = in->right;
            return;
        }
        if (G.time > 0.5f && (in->up || in->down)) {
            if (!G.prev_left && !G.prev_right) G.sel ^= 1;
        }
        G.prev_left = in->up;
        G.prev_right = in->down;
        /* GameOverSelectPhase binds only Navigate and Submit; there is no
         * cancel action in the PC result screen. */
        if ((in->jump_pressed || in->submit_pressed) && G.time > 0.5f) {
            /* GameOverSelectPhase.SubmitPush: BGM.Stop(FadeOutTime 1),
             * FadeIn(1), WaitForSeconds(1), then the selected action. */
            audio_fade_bgm(1.0f);
            G.fade_pending = (G.sel == 0) ? 11 : 12;
            G.fade_state = 1;
            G.fade_t = 0.0f;
            G.fade_dur = 1.0f;
        }
        return;
    }
    if (G.state == ST_NO_DATA) {
        if (in->jump_pressed) G.exit_flag = 1;
        /* A failed stage pack leaves the player in a working install; send
         * them back to the title instead of only out of the app. */
        if (in->back_pressed && G.no_data_reason == NO_DATA_PACK) {
            G.state = ST_TITLE;
            G.sel = 0;
            G.title_anim = 3.0f;
            title_music();
        }
        return;
    }
    update_menus(in, dt);
}

/* ------------------------------------------------------------------------- */
/* drawing                                                                   */
/* ------------------------------------------------------------------------- */

static float sx_of(float wx) { return (wx - G.camx) * PPU + VIEW_W * 0.5f; }
static float sy_of(float wy) { return VIEW_H * 0.5f - (wy - G.camy) * PPU; }

/* Unity sorts SpriteRenderers by SortingLayer first and SortingOrder second.
 * Default/Ground_Btm (layers 0/1) are behind Character (2); Ground_Top (4)
 * is the authored foreground lip and draws after the player and enemies. */
static int quad_is_foreground(const Quad *q)
{
    return q->order >= 40000 && q->order < 50000;
}

static void draw_stage_pass_ex(int foreground, unsigned char alpha_scale,
                               int ramp, float y0, float y1,
                               unsigned char a0, unsigned char a1)
{
    int order[512];
    int n = G.stage.nquads;
    if (n > 512) n = 512;
    for (int i = 0; i < n; i++) {
        order[i] = i;
        for (int j = i; j > 0; j--) {
            Quad *a = &G.stage.quads[order[j - 1]];
            Quad *b = &G.stage.quads[order[j]];
            /* level8's hand wall is a background card that must cover the
             * large Tatie silhouette baked into boss3_room_3.  The pack
             * stores the two cards in the opposite order, which left the
             * silhouette fully visible; the reference video shows only the
             * small slice of it left of the hand.  Keep both below the
             * player but draw the hand last in the background pass. */
            int ka = (G.stage_index == 5 && a->w > 20.0f) ? 9999 : a->order;
            int kb = (G.stage_index == 5 && b->w > 20.0f) ? 9999 : b->order;
            if (ka <= kb) break;
            int t = order[j - 1]; order[j - 1] = order[j]; order[j] = t;
        }
    }
    for (int oi = 0; oi < n; oi++) {
        int i = order[oi];
        Quad *q = &G.stage.quads[i];
        if (q->tex < 0 || q->tex >= G.stage.ntex) continue;
        if (q->order >= 50000 || q->a == 0) continue;
        int is_fg = quad_is_foreground(q);
        /* level8's 20.48-unit hand wall is authored behind the player in
         * the reference video.  The pack tags it 40002, so the foreground
         * pass drew it over the player at the boss trigger.  Keep that card
         * in the background pass. */
        if (G.stage_index == 5 && q->w > 20.0f) is_fg = 0;
        /* Stage 3's final tunnel has a B_1_2 foreground card at x 63.36..67.20
         * over the same opening as the B_2_2 background card.  The player was
         * therefore drawn between the two tunnel layers.  Put that last card
         * in the background pass so the whole tunnel stays behind her. */
        if (G.stage_index == 2 && q->order == 40004 &&
            q->cx - q->w * 0.5f >= 63.0f)
            is_fg = 0;
        if (is_fg != foreground) continue;

        /* The converter tags every StageBackImg child below -10000.  It is a
         * screen-space backdrop, not a world card.  It is a child of the PC
         * camera, so q->cx/q->cy hold its camera-local offset and it keeps
         * its authored world size. */
        if (q->order <= -10000) {
            float local_x = q->cx;
            /* CameraBackImage.Update: StageLeftPoint -25.04, StageRightPoint
             * 157.77, serialized minX 1.58 / maxX -1.58 (same in level3 and
             * level4).  The backdrop is camera-local and slides 3.16 units
             * from the left of the stage to the right. */
            if (G.stage_index == 2) {
                /* level7 has a StageBackImg parent at local x 0 and two
                 * BackStage layers at 0/17.28.  CameraBackImage moves only
                 * StageBackImg (order -30023) from minX 1.58 to maxX -1.58
                 * between its own StageLeftPoint (-22.49) and StageRightPoint
                 * (67.17).  The BackStage layers are separate camera children:
                 * ScrollingBackground moves them left by scrollSpeed/100 per
                 * 60 Hz frame (2.5 -> 1.5 u/s, 1.0 -> 0.6 u/s) and wraps at
                 * their 17.28-unit tile width. */
                if (q->order <= -30022) {
                    float u = (G.px - STAGE3_BACK_LEFT_X) /
                              (STAGE3_BACK_RIGHT_X - STAGE3_BACK_LEFT_X);
                    /* CameraBackImage.Update does not clamp its lerp. */
                    local_x = (1.58f - 3.16f * u) + q->cx;
                } else {
                    float speed = (q->order == -30020) ? 1.5f : 0.6f;
                    float scroll = fmodf(G.time * speed, 17.28f);
                    local_x = q->cx - scroll;
                }
            } else if ((G.stage_index == 0 || G.stage_index == 3) &&
                fabsf(q->cx - 0.61f) < 0.01f) {
                float u = (G.px + 25.04f) / (157.77f + 25.04f);
                if (u < 0.0f) u = 0.0f;
                if (u > 1.0f) u = 1.0f;
                local_x = 1.58f - 3.16f * u;
            }
            float bx = VIEW_W * 0.5f + local_x * PPU;
            float by = VIEW_H * 0.5f - q->cy * PPU;
            unsigned char ba = (unsigned char)((unsigned int)q->a * alpha_scale / 255u);
            /* level7's stage3_haikei_3 is a solid lavender StageBackImg.  The
             * PC video shows it as a faint lavender veil over the light-grey
             * camera clear, not an opaque purple sky.  The serialized sprite
             * colour alpha is not in the pack, so use the measured 0.2 veil. */
            if (G.stage_index == 2 && q->order <= -30023)
                ba = (unsigned char)((unsigned int)ba * 51u / 255u);
            unsigned char qr = 255, qg = 255, qb = 255;
            gfx_quad(G.stage.tex[q->tex].tex, bx, by,
                     q->w * PPU, q->h * PPU, 0, 0, 0, 1, 1,
                     qr, qg, qb, ba);
            continue;
        }
        float x = sx_of(q->cx);
        float y = sy_of(q->cy);
        float w = q->w * PPU;
        float h = q->h * PPU;
        if (x + w * 0.5f < -32 || x - w * 0.5f > VIEW_W + 32) continue;
        if (y + h * 0.5f < -32 || y - h * 0.5f > VIEW_H + 32) continue;
        /* Native-resolution pixel art: snap the layer to whole screen pixels
         * so nearest sampling cannot crawl/blur at fractional camera offsets. */
        if (q->angle == 0.0f) {
            x = roundf(x);
            y = roundf(y);
            w = roundf(w);
            h = roundf(h);
        }
        unsigned char qa = (unsigned char)((unsigned int)q->a * alpha_scale / 255u);
        if (ramp) {
            unsigned char ra0 = (unsigned char)((unsigned int)qa * a0 / 255u);
            unsigned char ra1 = (unsigned char)((unsigned int)qa * a1 / 255u);
            gfx_quad_alpha_ramp(G.stage.tex[q->tex].tex, x, y, w, h,
                                -q->angle * (float)M_PI / 180.0f,
                                q->u0, q->v0, q->u1, q->v1,
                                q->r, q->g, q->b, y0, y1, ra0, ra1);
        } else {
            gfx_quad(G.stage.tex[q->tex].tex, x, y, w, h,
                     -q->angle * (float)M_PI / 180.0f,
                     q->u0, q->v0, q->u1, q->v1, q->r, q->g, q->b, qa);
        }
    }
}

static void draw_stage_pass(int foreground, unsigned char alpha_scale)
{
    draw_stage_pass_ex(foreground, alpha_scale, 0, 0.0f, 1.0f, 255, 255);
}

static void draw_stage(void)
{
    /* PC camera clears to a cave colour; transparent gaps in the authored
     * layers must not become pure black holes on Vita. */
    if (G.stage_index == 1)       gfx_rect(0, 0, VIEW_W, VIEW_H, 50, 30, 62, 255);
    else if (G.stage_index == 2)  gfx_rect(0, 0, VIEW_W, VIEW_H, 190, 190, 195, 255);
    else                          gfx_rect(0, 0, VIEW_W, VIEW_H, 18, 9, 17, 255);
    draw_stage_pass(0, 255);
}

static void draw_stage_foreground(void)
{
    draw_stage_pass(1, 255);
}

/* The Stage-2 bulb clusters are authored stage art.  The earlier
 * stage2_bulb_light pass baked crops of that same art and redrew them at
 * order 60000+, which duplicated every bulb and clipped the crops at the
 * 72 px tile edge.  Draw the stage once and let the 86 authored 0.33-unit
 * map lights brighten it, exactly like PC URP 2D. */

/* Owner-approved capture presentation: rather than hiding the foreground
 * behind the capture pair with a hard scissor/lip, redraw the authored
 * foreground over the pair.  It starts as a near-transparent veil and ramps
 * up to fully opaque at the authored lower lip, so the archway/roots remain
 * readable and merge back into the rest of the foreground without a screen
 * cut.  Only the foreground's opaque texels affect the capture. */
static void draw_stage_foreground_fade(unsigned char ghost_alpha,
                                       unsigned char full_alpha,
                                       float y0, float y1)
{
    draw_stage_pass_ex(1, 255, 1, y0, y1, ghost_alpha, full_alpha);
}

/* SaiminFlame's soft pink aura (GlowColor 244,69,255).  The reference video
 * keeps the player's full-colour sprite; tinting the sprite texture itself
 * turned her into a flat purple silhouette.  Draw only this effect-glow
 * quad after the cave multiply. */
static void draw_saimin_glow_overlay(void)
{
    if (G.saimin_t <= 0 || G.h_active || G.down || !G.ui_effect_glow.tex)
        return;
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    gfx_quad(G.ui_effect_glow.tex, sx_of(G.px), sy_of(G.py - 0.15f),
             190.0f, 190.0f, 0, 0, 0, 1, 1, 244, 69, 255, 110);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

static void draw_player(void)
{
    int tex = -1;
    float w = 1.0f, h = 1.5f;
    /* The post-hit blink is a PC effect, but it must never erase the player
     * while an attack/shot clip is playing: those clips are the visible
     * feedback for the action. */
    int action_pose = (G.pstate >= PS_SHOT_STAND && G.pstate <= PS_JUMP_ATK) ||
                      G.pstate == PS_GETUP || G.pstate == PS_FUCK;
    if (!action_pose && !G.down && !G.h_active &&
        G.invuln > 0 && (G.invuln / 4) % 2) return;

    const char *clip = "pl/stand";
    float at = G.time;
    int saimin_draw = G.saimin_t > 0 && !G.down && !G.h_active &&
                      G.pstate != PS_DAMAGE &&
                      (G.pstate == PS_STAND || !G.on_ground);
    if (saimin_draw) {
        /* State_PL_Stand.OnUpdate plays AnimePlayer.Saimin, whose controller
         * state is udonge_H_saimin (eight frames over 0.8 s), not the single
         * held udonge_saimin_0 drawing.  Using pl/saimin froze the player on
         * that one pale sleeping pose for the whole timer.  The PC only
         * enters it from Stand; the port also starts it in midair so a
         * hypnotized fall shows the animation while gravity sinks the player
         * to the walkway.  Running, Damage, Down and Fuck keep their own
         * drawings while SaiminFlame is still counting. */
        clip = "pl/H_saimin";
        at = fmodf((300.0f - (float)G.saimin_t) / 60.0f, SAIMIN_CLIP_LEN);
    }
    else if (G.pstate == PS_RUN) { clip = "pl/run"; at = G.walk_time; }
    else if (G.pstate == PS_CROUCH) clip = "pl/crouch";
    else if (G.pstate == PS_JUMP) {
        /* PC splits the airborne animation into takeoff, rise and fall. */
        if (!G.on_ground && G.pvy > 0.5f) clip = "pl/jump_up";
        else if (!G.on_ground && G.pvy < -0.5f) clip = "pl/jump_btm";
        else clip = "pl/jump";
    }
    else if (G.pstate == PS_SHOT_STAND) { clip = "pl/shot_stand"; at = G.pstate_t; }
    else if (G.pstate == PS_SHOT_RUN) { clip = "pl/run_attack1"; at = G.pstate_t; }
    else if (G.pstate == PS_SHOT_AIR) { clip = "pl/shot_air"; at = G.pstate_t; }
    else if (G.pstate == PS_ATK1) { clip = "pl/attack1"; at = G.pstate_t; }
    else if (G.pstate == PS_ATK2) { clip = "pl/attack2"; at = G.pstate_t; }
    else if (G.pstate == PS_JUMP_ATK) { clip = "pl/jump_attack"; at = G.pstate_t; }
    else if (G.pstate == PS_DAMAGE) {
        /* State_Pl_Damage picks Hirumi_1/Hirumi_2 once.  Both are the first
         * authored drawings of the corresponding Down clips. */
        clip = G.damage_anim ? "pl/down2" : "pl/down";
        at = 0.0f;
    }
    else if (G.pstate == PS_FUCK) {
        /* State_Pl_Fuck plays the empty "Fuck" clip.  The last authored pose
         * is retained: Down_1/Down_2 when grabbed from the down state, or
         * Hirumi_1/Hirumi_2 when WhiteMon's contact entered Damage first. */
        if (G.capture_prev_pose == PS_DOWN) {
            clip = G.down_anim ? "pl/down2" : "pl/down";
            at = G.capture_prev_t;
        } else if (G.capture_prev_pose == PS_DAMAGE) {
            clip = G.damage_anim ? "pl/down2" : "pl/down";
            at = G.capture_prev_t;
        }
    }
    else if (G.pstate == PS_DOWN) {
        /* State_Pl_Down.OnEnter picks one of the two source drawings once. */
        clip = G.down_anim ? "pl/down2" : "pl/down";
        at = G.down_timer;
    }
    else if (G.pstate == PS_GETUP) {
        clip = "pl/down2";
        at = 0.5f - G.getup_t;
    }
    if (!saimin_draw && G.crouch_up_t > 0.0f && G.pstate == PS_STAND) {
        clip = "pl/crouch_up";
        at = 0.33f - G.crouch_up_t;
    } else if (!saimin_draw && G.land_t > 0.0f && G.pstate == PS_STAND) {
        clip = "pl/tyakuti";
        at = 0.17f - G.land_t;
    }

    float aw = 0, ah = 0;
    Stage *pstage = NULL;
    if (player_frame(clip, at, &tex, &aw, &ah, &pstage) &&
        aw > 0.01f && ah > 0.01f) {
        /* PC swaps sprite rects per pose; the authored pivot keeps the
         * character's body aligned.  Do not normalise poses to Stand. */
        float dw = aw, dh = ah;
        float ppx, ppy;
        player_pivot(clip, &ppx, &ppy);
        /* The authored pivot is the feet point; the canvas has transparent
         * padding below it.  Centring the canvas instead left Udonge about
         * 19 px above the ground/platform floor. */
        float feet = G.py - PL_HH;
        /* ppy is measured from the bottom of the authored canvas.  The
         * canvas centre therefore sits (0.5 - ppy) above the feet point; the
         * old (ppy - 0.5) sign put almost the whole sprite *below* the
         * collision feet, which looked exactly like falling through the
         * foreground floor. */
        float cy = feet + (0.5f - ppy) * dh;
        float cx = G.px + (0.5f - ppx) * dw * G.facing;
        float bob = (G.pstate == PS_RUN && G.on_ground) ? sinf(G.walk_time * 20.0f) * 0.018f : 0;
        /* Snap actor quads to whole pixels: the art is native pixel art and
         * a fractional screen position makes nearest sampling crawl/blur. */
        /* Keep the transform sub-pixel.  Rounding the player to whole screen
         * pixels while the camera interpolates makes running over slopes look
         * like a 1 px stutter; the PC renders the sprite at the interpolated
         * transform instead. */
        float qx = sx_of(cx), qy = sy_of(cy + bob);
        float qw = dw * PPU * G.facing, qh = dh * PPU;
        gfx_quad(pstage->tex[tex].tex, qx, qy, qw, qh,
                 0, 0, 0, 1, 1, 255, 255, 255, 255);
        /* The reference video keeps the player's full-colour sprite during
         * SaiminFlame; only the soft pink aura is additive.  Tinting the
         * sprite itself turned her into a flat purple silhouette. */
    } else if (G.loaded && pack_char(&G.stage, 0, &tex, &w, &h)) {
        float ph = G.crouch ? h * 0.62f : h;
        float cy = G.py - PL_HH + ph * 0.5f;
        float qx = sx_of(G.px), qy = sy_of(cy);
        float qw = w * PPU * G.facing, qh = ph * PPU;
        gfx_quad(G.stage.tex[tex].tex, qx, qy, qw, qh, 0, 0, 0, 1, 1,
                 255, 255, 255, 255);
    } else {
        gfx_rect(sx_of(G.px) - 18, sy_of(G.py) - 42, 36, 84, 210, 180, 230, 255);
    }
}

/* PC level5 Player/SpiderWebMode: Character layer 2, order 1000.  The
 * authored child sits at local y +0.611 and uses the 121x119 boss_web sprite.
 * Only the gameplay Player owns a live renderer; the other serialized copy is
 * the inactive scale-zero Player template. */
static void draw_player_web_overlay(void)
{
    if (G.web_vis_t <= 0 || G.h_active || !G.ui_boss_web.tex) return;
    float feet = G.py - PL_HH;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gfx_quad(G.ui_boss_web.tex, sx_of(G.px), sy_of(feet + 0.611f),
             (float)G.ui_boss_web.w, (float)G.ui_boss_web.h,
             0, 0, 0, 1, 1, 255, 255, 255, 255);
}

static const char *enemy_anim_clip(Enemy *e, float *at)
{
    if (G.h_world == 2 && G.h_active && e->id == 13 &&
        (int)(e - G.enemies) == G.h_enemy) {
        *at = G.h_anim_t;
        return fake_h_clip_name(G.h_fake_mode, G.h_fake_stage);
    }
    *at = e->anim_t;
    /* The Stage 1 monsters have no death drawing in the PC prefab; their
     * break effect is the death visual and the sprite holds the pose it died
     * in while it fades.  e1/tentacle_botu is a capture/H clip and must never
     * be used here: doing so flashed the capture drawing on tentacle death. */
    if (e->dead) {
        /* No species has an authored death drawing.  Keep the clip they died
         * in (anim_t stops when the enemy update returns) so the break effect
         * fades the actual last pose instead of snapping to base. */
    }
    if (!e->dead && G.h_world && G.h_enemy >= 0 &&
        G.h_enemy < G.nenemies && e == &G.enemies[G.h_enemy]) {
        *at = G.h_anim_t;
        const CaptureProfile *p = capture_profile(G.h_enemy_id);
        if (p) {
            if (G.h_phase == 1) return p->clip_break;
            if (G.h_enemy_id == 12) {
                if (G.h_anim_t < 0.310f) return "e12/boss_2_h_success";
                *at = G.h_anim_t - 0.310f;
                return p->clip_loop;
            }
            /* State_Spider_Fuck resets _fuckCounter at 950 and explicitly
             * plays sex2, not the pre-break sex1 loop. */
            if (G.h_phase == 2 && G.h_enemy_id == 11)
                return "e11/spider_sex2";
            return p->clip_loop;
        }
    }
    switch (e->id) {
    case 1:
        /* State 1 is Attack; state 2 is DrawNear, which plays the same
         * authored attack clip while it moves. */
        if (e->ai_state == 1 || e->ai_state == 2)
            return "e1/tentacle_attack";
        return "e1/tentacle_stand";
    case 2:
        if (e->ai_state == 3) return "e2/frog_jump_1";
        if (!e->on_ground) return "e2/frog_jump_2";
        if (e->ai_state == 1 && e->jump_frames > 10) {
            /* PC State_Enemy2_Jump plays jump_3 on landing, then shows
             * frog_stand and faces the player until the 180-frame reset.
             * e2/frog_jump_3 is one frame at 12.5 fps (0.08 s). */
            if (e->anim_t < 0.08f) return "e2/frog_jump_3";
            return "e2/frog_stand";
        }
        return "e2/frog_stand";
    case 3:
        return e->ai_state == 1 ? "e3/Slime_Blue_attack" : "e3/Slime_Blue_stand";
    case 4: {
        /* SetActive at 3.381 s starts the default loop state.  PlayAnime(
         * "attack_slow") interrupts it at 3.881 s; that state runs the attack
         * clip at 0.3 speed until normalized 0.6875, then returns to loop.
         * The fight state carries ai_t = 0.71667 s so the controller resumes
         * on its real phase instead of restarting (first bomb would otherwise
         * be 0.88 s late). */
        if (G.stage_index == 3 && G.boss_state == 3) {
            /* PlayAnime("loop_end") started clip 0 again at the killing hit. */
            *at = fmodf(e->anim_t, 0.48f);
            if (*at < 0.0f) *at += 0.48f;
            return "e4/boss_1_mouth_loop";
        }
        if (G.stage_index == 3 && G.boss_state == 1 && G.boss_shown) {
            if (G.boss_intro_t < BOSS1_SLOW_T) {
                *at = fmodf(G.boss_intro_t - BOSS1_SHOW_T, 0.48f);
                if (*at < 0.0f) *at += 0.48f;
                return "e4/boss_1_mouth_loop";
            }
            if (G.boss_intro_t < BOSS1_READY_T) {
                *at = (G.boss_intro_t - BOSS1_SLOW_T) * 0.3f;
                return "e4/boss_1_mouth_attack";
            }
            *at = fmodf(G.boss_intro_t - BOSS1_READY_T, 0.48f);
            return "e4/boss_1_mouth_loop";
        }
        float cycle = fmodf(e->ai_t, 2.96f);
        if (cycle < 0.0f) cycle += 2.96f;
        if (cycle >= 2.4f) {
            *at = cycle - 2.4f;
            return "e4/boss_1_mouth_attack";
        }
        *at = fmodf(cycle, 0.48f);
        return "e4/boss_1_mouth_loop";
    }
    case 5: return "e5/leech_stand";  /* authored nest gas-puff loop */
    case 6:
        /* JumpState plays the four spawn frames only while the worm is
         * still airborne from the nest.  Once it lands, the state machine
         * stays in Move; a one-frame ground probe must not flash spawn. */
        return e->ai_state == 1 ? "e5/leech_spawn" : "e5/leech_walk";
    case 8: return "e8/tentacle_floor_loop";
    case 9:
        if (e->ai_state == 1) return "e9/RedSlime_attack";
        if (e->ai_state == 2) return "e9/RedSlime_jamp";
        if (e->ai_state == 3) return "e9/RedSlime_jamp_down";
        return "e9/RedSlime_stand";
    case 10:
        if (e->ai_state == 1) return "e10/WhiteMon_shot";
        return "e10/WhiteMon_wait";
    case 11:
        /* State_Spider_walk.OnEnter plays "walk" and keeps it for the whole
         * 30-60 frame walk, even when MoveCharaX(airGoFlg:true) leaves the
         * rigidbody airborne for a frame on a step.  Only the separate
         * State_Spider_fall uses the fall drawing.  Selecting fall from the
         * ground flag made a walking spider show one static frame. */
        if (e->ai_state == 2)
            return e->vy > 0.0f ? "e11/spider_walk" : "e11/spider_fall";
        return (e->ai_state == 1) ? "e11/spider_walk" : "e11/spider_wait";
    case 12: {
        /* Stage2Boss.BossEndEffect starts State_Boss2_Down on the killing
         * hit (PlayAnime("N")); at 2.7 s it calls PlayAnime("down"), the
         * authored collapsed pose held through the 1.7 s aftermath. */
        if (e->boss && G.boss_state == 3) {
            *at = 0.0f;
            return G.boss_dead_t >= 2.7f ? "e12/boss_2_down" : "e12/boss_2_N";
        }
        /* actor_frame() takes seconds (idx = t * fps), so every time below
         * is the authored clip time. */
        if (e->ai_state == BOSS2_ATTACK) {
            int i = (e->phase < 0 || e->phase > 2) ? 0 : e->phase;
            *at = e->ai_t;
            if (i == 2) return "e12/boss_2_A3";
            if (i == 1) return "e12/boss_2_A2";
            return "e12/boss_2_A1";
        }
        if (e->ai_state == BOSS2_NEAR) {
            if (e->ai_t < BOSS2_NEAR_SWITCH) {
                *at = e->ai_t;
                return "e12/boss_2_yobi_hobaku";
            }
            *at = e->ai_t - BOSS2_NEAR_SWITCH;
            if (*at > BOSS2_A_LEN[2] - 0.02f) *at = BOSS2_A_LEN[2] - 0.02f;
            return "e12/boss_2_A3";
        }
        if (e->ai_state == BOSS2_MOVE) {
            if (e->move_phase == 3) {
                *at = e->ai_t;
                return "e12/boss_2_tyakuti";
            }
            if (e->move_phase == 1) {
                *at = e->ai_t;                 /* J wind-up, 0 -> 0.49 */
                return "e12/boss_2_J";
            }
            if (e->move_phase == 2) {
                *at = BOSS2_DOMOVE + e->ai_t;  /* airborne J from 0.69 */
                return "e12/boss_2_J";
            }
            return "e12/boss_2_N";
        }
        if (e->ai_state == BOSS2_JUMP) {
            *at = e->ai_t;
            if (e->move_phase == 1)
                *at = BOSS2_J_KEY + (float)e->jump_frames / 60.0f;
            else if (e->move_phase == 2)
                *at = BOSS2_J_KEY + BOSS2_DOMOVE;
            if (*at > BOSS2_J_LEN - 0.02f) *at = BOSS2_J_LEN - 0.02f;
            return "e12/boss_2_J";
        }
        if (e->ai_state == BOSS2_FALL) {
            *at = e->ai_t;
            if (e->move_phase == 1) return "e12/boss_2_tyakuti";
            return "e12/boss_2_fall";
        }
        return "e12/boss_2_N";
    }
    case 13:
        /* State_NUdonge_Dash plays Dash for its whole 120-frame state;
         * State_NUdonge_Jump alternates Jump while rising and Fall while
         * falling.  Everything else (spawn invulnerability and both waits)
         * uses Wait. */
        if (e->ai_state == 3 && e->ai_t < 0.02f)
            return "e13/udonge_enemy_Jump";
        if (!e->on_ground) return "e13/udonge_enemy_Fall";
        if (e->ai_state == 1) { *at = e->ai_t; return "e13/udonge_enemy_Dash"; }
        return "e13/udonge_enemy_Wait";
    case 15:
        return e->variant == 2 ? "e15/base_2" :
               e->variant == 3 ? "e15/base_3" : "e15/base";
    case 14:
        if (G.boss_state == 3) {
            *at = G.boss_dead_t;
            return "e14/boss_3_gekiha";
        }
        /* Stage3Boss.Boss登場EffectCol calls PlayAnime("attack") directly;
         * it does not run the attack_chage states. */
        if (G.boss_state == 1) {
            *at = G.boss_intro_t;
            if (*at > BOSS3_ATTACK_LEN - 0.02f) *at = BOSS3_ATTACK_LEN - 0.02f;
            return "e14/boss_3_attack";
        }
        if (e->turn_t > 0.0f) {
            *at = BOSS3_TURN_LEN - e->turn_t;
            return "e14/boss_3_hurimuki";
        }
        if (e->phase == 1) {
            if (e->ai_t < BOSS3_ATTACK_CHAGE) {
                *at = e->ai_t;
                return "e14/boss_3_attack_chage";
            }
            *at = e->ai_t - BOSS3_ATTACK_CHAGE;
            if (*at > BOSS3_ATTACK_LEN - 0.02f)
                *at = BOSS3_ATTACK_LEN - 0.02f;
            return "e14/boss_3_attack";
        }
        return "e14/boss_3_float";
    case 41: return "e41/boss1_tentacle_loop";
    default: break;
    }
    return "";
}

/* Enemy7 is one prefab made of the body, its tip, one eye and one or two
 * 60 HP weakpoint cores.  The body itself is invulnerable. */
static void draw_enemy7(Enemy *e)
{
    int tex = -1;
    float aw = 0, ah = 0;
    unsigned char r = 255, g = 255, b = 255;
    if (e->hit_flash_t > 0.0f) { g = 120; b = 120; }
    const float tip_w = 0.42f * PPU, tip_h = 0.49f * PPU;
    const float body_w = 1.42f * PPU, body_h = 3.95f * PPU;
    const float core_w = 0.62f * PPU, core_h = 0.64f * PPU;
    const float eye_sz = 0.21f * PPU;
    /* The pack stores the body's centre.  Child transforms below are authored
     * relative to the 7.2%-from-bottom pivot, so recover that pivot first. */
    const float pivot_y = e->y - (0.5f - 0.072f) * 3.95f;

    /* Tip sits in front of the body at the very top. */
    if (enemy_frame(e, "e7/tip", 0, &tex, &aw, &ah))
        gfx_quad(enemy_pack(e)->tex[tex].tex, floorf(sx_of(e->x - 0.294f)),
                 floorf(sy_of(pivot_y + 3.205f)), tip_w, tip_h,
                 0, 0, 0, 1, 1, r, g, b, 255);

    /* Eye blinks on a slow idle cycle, matching the gallery stand loop.  It
     * is drawn first: the body covers everything outside its eyehole. */
    float blink = fmodf(G.time + e->home_x * 0.11f, 3.4f);
    if (blink < 2.86f || blink > 3.00f) {
        float ex, ey;
        enemy7_eye_sprite_pos(e, pivot_y, &ex, &ey);
        if (enemy_frame(e, "e7/eye", 0, &tex, &aw, &ah))
            gfx_quad(enemy_pack(e)->tex[tex].tex, floorf(sx_of(ex)),
                     floorf(sy_of(ey)), eye_sz, eye_sz,
                     0, 0, 0, 1, 1, r, g, b, 255);
    }

    /* Body is drawn on its centre; the authored pivot is inside the 395 px
     * canvas at 7.2%, not at the sprite centre. */
    if (enemy_frame(e, "e7/stand", 0, &tex, &aw, &ah)) {
        GLuint btex = enemy_pack(e)->tex[tex].tex;
        gfx_quad(btex, floorf(sx_of(e->x)), floorf(sy_of(e->y)),
                 body_w, body_h, 0, 0, 0, 1, 1, r, g, b, 255);
    }

    /* Each core is an independent 60 HP target and stays until its own HP
     * reaches zero; Enemy7_2's core additionally bobs 1.275 units. */
    if (enemy_frame(e, "e7/core", 0, &tex, &aw, &ah)) {
        for (int i = 0; i < e->core_count; i++) {
            if (!e->core_alive[i]) continue;
            float cy = pivot_y + 0.846f + 1.134f * (float)i +
                       enemy7_core_bob(e, i);
            gfx_quad(enemy_pack(e)->tex[tex].tex,
                     floorf(sx_of(e->x + E7_CORE_DX)), floorf(sy_of(cy)),
                     core_w, core_h, 0, 0, 0, 1, 1, r, g, b, 255);
            if (e->core_flash_t[i] > 0.0f) {
                /* The hit core itself brightens; the other core must not. */
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                gfx_quad(enemy_pack(e)->tex[tex].tex,
                         floorf(sx_of(e->x + E7_CORE_DX)), floorf(sy_of(cy)),
                         core_w * 1.18f, core_h * 1.12f, 0, 0, 0, 1, 1,
                         255, 26, 26, 105);
                gfx_quad(enemy_pack(e)->tex[tex].tex,
                         floorf(sx_of(e->x + E7_CORE_DX)), floorf(sy_of(cy)),
                         core_w, core_h, 0, 0, 0, 1, 1,
                         255, 45, 25, 160);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }
        }
    }
}

/* PC enemies do not have an authored turn-around clip.  Their state scripts
 * snap localScale.x between (-1,1,1) and (1,1,1): standard enemy art faces
 * left in its source pose, while WhiteMon and the fake Udonge face right.
 * Boss1 (id 4) has a fixed SpriteRenderer orientation, and the static
 * nests/beds/webs never turn.  Draw with the authored scale, not the
 * movement sign. */
static float enemy_art_scale_x(const Enemy *e)
{
    switch (e->id) {
    case 4: case 5: case 7: case 8: case 15: case 41:
        return 1.0f;
    case 10: case 13: case 14:
        return e->dir < 0 ? -1.0f : 1.0f;
    default:
        return e->dir < 0 ? 1.0f : -1.0f;
    }
}

/* SpriteRenderer mirrors around its authored pivot, not the packed canvas
 * centre.  Enemy1's tentacle pivot is x=0.62, so mirroring the 2.68-wide
 * canvas around 0.50 shifted its visible body by 0.64 world units on every
 * turn.  Offset the draw centre by that pivot distance whenever the negative
 * width flips the art. */
static float enemy_flip_pivot_dx(const Enemy *e, float w_world, float scale_x)
{
    if (scale_x >= 0.0f || e->id != 1) return 0.0f;
    return (0.62f - 0.5f) * 2.0f * w_world;
}

static void draw_enemies_ex(int webs_only)
{
    for (int i = 0; i < G.nenemies; i++) {
        Enemy *e = &G.enemies[i];
        if (!e->active || (e->dead && e->death_t <= 0.0f)) continue;
        /* Spider webs are gameplay barriers with their own PC sorting layer.
         * level5 serializes them at Character (sorting layer 2), order 0;
         * enemies are Character order 1 and Udonge is Character order 999.
         * Keep them in a separate pass at that authored order. */
        if ((e->id == 15) != webs_only) continue;
        float ex = sx_of(e->x), ey = sy_of(e->y);
        if (ex < -240.0f || ex > VIEW_W + 240.0f ||
            ey < -320.0f || ey > VIEW_H + 260.0f) continue;
        if (e->id == 7) { draw_enemy7(e); continue; }
        if (e->id == 13 && e->ai_state == 4) continue;  /* NearFuck hidden */
        if (G.h_world == 2 && G.h_active &&
            (int)(e - G.enemies) == G.h_enemy) {
            /* Draw the native authored H drawing from h/fake13.udp.  The
             * gameplay actor bank holds the same clips at 68x42, which is
             * visibly soft under the 1.35 close-up camera. */
            int ftex = -1;
            float fw = 0, fh = 0;
            if (G.hfake_loaded) {
                const char *fclip = fake_h_clip_name(G.h_fake_mode,
                                                     G.h_fake_stage);
                int first = 0, count = 0, loop = 1;
                float fps = 11.111f;
                if (pack_stream_anim(&G.hfake, fclip, &first, &count, &fps,
                                     &loop) && count > 0) {
                    int idx = (int)(G.h_anim_t * fps);
                    if (loop) idx %= count;
                    else if (idx >= count) idx = count - 1;
                    PackTexture ft;
                    if (pack_stream_frame(&G.hfake, first + idx, &ft)) {
                        ftex = ft.tex;
                        fw = FAKE_H_W;
                        fh = FAKE_H_H;
                    }
                }
            }
            if (ftex >= 0) {
                fake_h_last_tex = ftex;
                fake_h_last_w = fw;
                fake_h_last_h = fh;
                fake_h_have_frame = 1;
                gfx_quad(ftex, sx_of(e->x), sy_of(e->y),
                         fw * PPU, fh * PPU, 0, 0, 0, 1, 1,
                         255, 255, 255, 255);
                continue;
            }
            /* The pair has drawn before, so the pack is present: keep the last
             * frame while the stream is open, otherwise skip the actor.  Never
             * fall through to the placeholder during a capture. */
            if (fake_h_have_frame) {
                if (G.hfake_loaded && fake_h_last_tex) {
                    gfx_quad(fake_h_last_tex, sx_of(e->x), sy_of(e->y),
                             fake_h_last_w * PPU, fake_h_last_h * PPU,
                             0, 0, 0, 1, 1, 255, 255, 255, 255);
                }
                continue;
            }
        }
        /* A monster can start in the downscaled actor bank and get its native
         * gallery bank prefetched a frame later.  Recompute the canvas->world
         * scale when that happens, or the native frame is drawn at the old
         * downscaled ratio (the tentacle grew ~1.8x when its e1 pack loaded). */
        if (e->art_pack != enemy_pack(e)) enemy_fit_art(e);
        int tex = -1;
        float w = e->w, h = e->h;
        char clip[48];
        float at = e->anim_t;
        const char *state_clip = enemy_anim_clip(e, &at);
        snprintf(clip, sizeof(clip), "%s", state_clip);
        int aw_i = 0;
        float aw = 0, ah = 0;
        /* actor_frame_in() caches by clip pointer, assuming literal names.
         * `clip` is a stack buffer reused every enemy and every state, so
         * passing it here made the first state's frame table stick: a spider
         * that entered walk kept the one-frame wait table and its legs never
         * moved.  Pass the literal returned by enemy_anim_clip(); the buffer
         * is only for the fallback name. */
        if ((!clip[0] || !enemy_frame(e, state_clip, at, &aw_i, &aw, &ah)) &&
                   !enemy_frame(e, (snprintf(clip, sizeof(clip), "e%d/base", e->id), clip),
                                e->anim_t, &aw_i, &aw, &ah)) {
            clip[0] = '\0';
        }
#if UDONGE_PREVIEW == 60
        {
            static unsigned draw_n;
            if (e->id == 11 && draw_n++ % 12 == 0)
                npc_diag("p60 draw clip=%s tex=%d at=%.3f", clip, aw_i,
                         (double)at);
        }
#endif
        if (clip[0]) {
            /* Same rule as the player: native PPU rect for every frame.
             * Per-frame height fitting made walk/attack frames balloon or
             * shrink relative to the idle frame. */
            float dw = aw * e->art_sx, dh = ah * e->art_sy;
            unsigned char r = 255, g = 255, b = 255, alpha = 255;
            float death_k = 1.0f;
            /* The red hit reaction belongs to a living target.  Once the
             * killing blow lands the corpse fades with only the authored
             * break effect, instead of flashing a capture-style red frame. */
            if (e->hit_flash_t > 0.0f) { g = 54; b = 54; }
            if (e->dead) {
                /* death_t is .30 s for every species; use the same span for
                 * the alpha so the corpse starts fully opaque. */
                const float span = 0.30f;
                float k = span > 0.0f ? e->death_t / span : 0.0f;
                if (k < 0.0f) k = 0.0f;
                if (k > 1.0f) k = 1.0f;
                death_k = k;
                alpha = (unsigned char)(255.0f * k);
                if (e->id == 15) {
                    /* State_SpiderWeb_Death scales localScale.y to zero and
                     * never fades the drawing. */
                    alpha = 255;
                    dh *= k;
                }
            }
            /* The art pivot is the feet line, not the canvas centre for the
             * tall/short enemies.  Anchor the drawn canvas to the same foot
             * point the grounding pass used; otherwise a frog whose pivot is
             * 37% from the bottom still sinks 13% of its height into the lip. */
            /* The converter already converted the authored pivot to the
             * sprite centre, so draw the canvas centred on e->y. */
            float ecy = e->y;
            /* Species without an authored collapse drawing sink slightly as
             * they fade, so the break reads as a death instead of a pop. */
            if (e->dead && e->id != 1)
                ecy -= (1.0f - death_k) * 0.22f;
            float eshx = 0.0f, eshy = 0.0f;
            if (e->boss && G.boss_state == 3 && G.boss_dead_t >= 0.7f &&
                G.boss_dead_t < 4.4f &&
                (G.stage_index == 3 || G.stage_index == 4)) {
                /* Stage1/2 boss view DOShakePosition(10, .05, 50, 1); both
                 * call DOKill at 4.4 s.  Stage3Boss has no view shake. */
                float st = G.boss_dead_t - 0.7f;
                eshx = sinf(st * 137.0f) * 0.05f * PPU;
                eshy = cosf(st * 151.0f) * 0.05f * PPU;
            }
            Stage *ep = enemy_pack(e);
            if (!ep || aw_i < 0 || aw_i >= ep->ntex || !ep->tex[aw_i].tex)
                continue;   /* an absent native bank must not draw texture 0 */
            GLuint etex = ep->tex[aw_i].tex;
            float esx = enemy_art_scale_x(e);
            float eflip = enemy_flip_pivot_dx(e, dw, esx) * PPU;
            if (e->hit_flash_t > 0.0f) {
                /* A bright additive red silhouette plus a wider halo.  The
                 * old dark-red tint alone disappeared against dark stage art,
                 * which made every non-lethal hit look like it did nothing. */
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                gfx_quad(etex, sx_of(e->x) + eshx + eflip * 1.26f,
                         sy_of(ecy) + eshy,
                         dw * PPU * 1.26f * esx, dh * PPU * 1.20f,
                         0, 0, 0, 1, 1, 255, 26, 26, 90);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }
            gfx_quad(etex, sx_of(e->x) + eshx + eflip,
                     sy_of(ecy) + eshy,
                     dw * PPU * esx, dh * PPU,
                     0, 0, 0, 1, 1, r, g, b, alpha);
            if (e->hit_flash_t > 0.0f) {
                /* Additive red on top of the body so the whole silhouette
                 * visibly flashes, not just a thin border behind it. */
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                gfx_quad(etex, sx_of(e->x) + eshx + eflip,
                         sy_of(ecy) + eshy,
                         dw * PPU * esx, dh * PPU,
                         0, 0, 0, 1, 1, 255, 45, 25, 150);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }
        } else if (G.loaded && pack_char(&G.stage, e->id, &tex, &w, &h)) {
            unsigned char r = 255, g = 255, b = 255;
            float ecy = e->y;
            float esx = enemy_art_scale_x(e);
            float eflip = enemy_flip_pivot_dx(e, w, esx) * PPU;
            if (e->hit_flash_t > 0.0f) { g = 54; b = 54; }
            if (e->hit_flash_t > 0.0f) {
                GLuint stex = G.stage.tex[tex].tex;
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                gfx_quad(stex, sx_of(e->x) + eflip * 1.26f, sy_of(ecy),
                         w * PPU * 1.26f * esx,
                         h * PPU * 1.20f, 0, 0, 0, 1, 1,
                         255, 26, 26, 90);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }
            gfx_quad(G.stage.tex[tex].tex, sx_of(e->x) + eflip, sy_of(ecy),
                     w * PPU * esx, h * PPU, 0, 0, 0, 1, 1, r, g, b, 255);
            if (e->hit_flash_t > 0.0f) {
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                gfx_quad(G.stage.tex[tex].tex, sx_of(e->x) + eflip, sy_of(ecy),
                         w * PPU * esx, h * PPU, 0, 0, 0, 1, 1,
                         255, 45, 25, 150);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            }
        } else {
            gfx_rect(sx_of(e->x) - 24, sy_of(e->y) - 30, 48, 60,
                     180, 80, 120, 255);
        }
    }
}

static void draw_enemies(void)
{
    draw_enemies_ex(0);
}

/* PC level5 sorting (serialized SpriteRenderer / SortingGroup data):
 *   Enemy15 webs             Character (sorting layer 2), order 0
 *   spiders/WhiteMon/Red     Character, order 1
 *   Player (Udonge)          Character, order 999
 *   Ground_Top foreground    sorting layer 4
 *   DamageNumber prefab      Effect (layer 5), order 1000
 * Call this after draw_stage() and before draw_enemies(), so web lines stay
 * below actors, foreground, effects and damage numbers like the PC.  Stage 2
 * normal play uses the half-strength cave-light pass, so the Character-0
 * pass stays readable. */
static void draw_web_barriers(void)
{
    draw_enemies_ex(1);
}

/* PC level5 heal pickups serialize on Character 2, order 0.  Stage 3's
 * StageWall prefabs are the same layer at order 1 and are kept in the
 * separate post-enemy pass below. */
static void draw_props_ex(int only_fake_boss)
{
    for (int i = 0; i < G.nprops; i++) {
        Prop *p = &G.props[i];
        if (!p->active) continue;
        if (only_fake_boss && p->type != 9) continue;
        float x = sx_of(p->x), y = sy_of(p->y);
        int ptex = -1;
        float pw = 0, ph = 0;
        if (p->type == 3) {
            /* Exact kaihuku sprite from the stage scene.  The PC heart has
             * only the HDR post-process bloom, not a separate pulse halo. */
            int have_heart = G.loaded &&
                             pack_char(&G.stage, 100, &ptex, &pw, &ph);
            if (have_heart) {
                gfx_quad(G.stage.tex[ptex].tex, x, y + ph * PPU * 0.5f,
                         pw * PPU, ph * PPU, 0, 0, 0, 1, 1,
                         255, 255, 255, 255);
            } else {
                gfx_rect(x - 12, y - 12, 24, 24, 90, 240, 150, 235);
            }
        } else if (p->type == 5) {
            /* UdongePopPoint is an invisible trigger on PC. */
        } else if (p->type == 9) {
            /* Stage3BossGimmick's authored SpriteRenderer/Animator.  The
             * helper bank contains float, hurimuki, chage_kaisi, chage and
             * attack_oku, the states this script actually probes. */
            const char *clip = "e14/boss_3_float";
            float at = p->t;
            if (p->turn_t > 0.0f) {
                clip = "e14/boss_3_hurimuki";
                at = BOSS3_TURN_LEN - p->turn_t;
            } else if (p->phase == 1) {
                if (p->phase_t < BOSS3_CHAGE_KAISI_DUR) {
                    clip = "e14/boss_3_chage_kaisi";
                    at = p->phase_t;
                } else {
                    clip = "e14/boss_3_chage";
                    at = p->phase_t - BOSS3_CHAGE_KAISI_DUR;
                }
            } else if (p->phase == 2) {
                clip = "e14/boss_3_attack_oku";
                at = p->phase_t;
            }
            int ftex = -1;
            float aw = 0, ah = 0;
            if (g_fake_boss_loaded &&
                actor_frame_in(&g_fake_boss, clip, at, &ftex, &aw, &ah) &&
                ftex >= 0 && ftex < g_fake_boss.ntex &&
                g_fake_boss.tex[ftex].tex) {
                float u0 = p->facing < 0 ? 1.0f : 0.0f;
                float u1 = p->facing < 0 ? 0.0f : 1.0f;
                gfx_quad(g_fake_boss.tex[ftex].tex, x, y,
                         aw * PPU * FAKE_BOSS_SCALE,
                         ah * PPU * FAKE_BOSS_SCALE,
                         0, u0, 0, u1, 1,
                         255, 255, 255, 255);
            } else {
                gfx_rect(x - 45, y - 35, 90, 70, 160, 70, 120, 255);
            }
        } else if (p->type == 6) {
            /* Checkpoint flags are drawn by draw_save_flags() before the
             * enemies, on the same Character-0 layer as the PC SavePoint. */
        }
        /* type 4 StageWalls and type 8 boss-arena walls are handled below. */
    }
}

static void draw_props(void)
{
    draw_props_ex(0);
}

/* StageWall prefabs (Stage 3) serialize on Character 2, order 1, the same
 * order as enemies.  They stay after the enemy pass, before the player. */
static void draw_breakables(void)
{
    for (int i = 0; i < G.nprops; i++) {
        Prop *p = &G.props[i];
        if (!p->active || p->type != 4) continue;
        int ptex = -1;
        float pw = 0, ph = 0;
        if (G.loaded && pack_char(&G.stage, 101, &ptex, &pw, &ph)) {
            /* stage3_wall_break is a 32x258 card with a centred pivot; the
             * transform is the card centre, not its base. */
            gfx_quad(G.stage.tex[ptex].tex, sx_of(p->x), sy_of(p->y),
                     pw * PPU, ph * PPU, 0, 0, 0, 1, 1,
                     255, 255, 255, 255);
        }
    }
}

/* RedFlash remains a camera-space overlay.  Keep its old draw slot while the
 * Character-0 pickups move ahead of the actors. */
static float redflash_effect_at(float t)
{
    if (t < 0.0f) return 0.0f;
    if (t < 0.2f) return t / 0.2f;
    if (t < 0.6f) return 1.0f - (t - 0.2f) / 0.4f;
    return 0.0f;
}

static void draw_red_flash(void)
{
    /* RedFlashGimmick drives a full-screen sprite with the serialized red
     * Light2D colour (1, 0, 0).  The chage pulse peaks at EffectValue 0.15;
     * the attack tweens ramp 0 -> 1 over 0.2 s and back over 0.4 s. */
    /* RedFlashGimmick sets the authored Red sprite's colour alpha to
     * EffectValue.  Use that full-screen sprite, not a solid colour rect:
     * its own texture supplies the vignette the reference video shows. */
    float redflash = G.redflash_pulse;
    if (G.flash_on) {
        float f = redflash_effect_at(G.flash_t);
        if (f > redflash) redflash = f;
    }
    if (G.fake_flash_on) {
        float f = redflash_effect_at(G.fake_flash_t);
        if (f > redflash) redflash = f;
    }
    if (redflash > 0.0f) {
        int a = (int)(redflash * 255.0f + 0.5f);
        if (G.ui_effect_red_ok && G.ui_effect_red.tex) {
            gfx_quad(G.ui_effect_red.tex, VIEW_W * 0.5f, VIEW_H * 0.5f,
                     VIEW_W, VIEW_H, 0, 0, 0, 1, 1,
                     255, 255, 255, (unsigned char)a);
        } else {
            gfx_rect(0, 0, VIEW_W, VIEW_H, 255, 0, 0, a);
        }
    }
}

static void draw_save_flags(void)
{
    for (int i = 0; i < G.nprops; i++) {
        Prop *p = &G.props[i];
        if (!p->active || p->type != 6) continue;
        float x = sx_of(p->x);
        float base = sy_of(p->draw_y);
        if (G.ui_save.w > 0) {
            /* draw_y is the flag base.  Use the authored 0.575 half-height,
             * not the trimmed PNG height, so the sprite centre is exact. */
            gfx_quad(G.ui_save.tex, x,
                     sy_of(p->draw_y + SAVE_FLAG_HALF_H),
                     G.ui_save.w, G.ui_save.h,
                     0, 0, 0, 1, 1, 255, 255, 255, 255);
        } else {
            gfx_rect(x - 14, base - 38, 28, 38, 70, 200, 230, 180);
            gfx_rect(x - 8, base - 30, 16, 6, 255, 255, 255, 220);
        }
    }
}

static void draw_h_image(int final_frame)
{
    if (G.h_loaded) {
        int first = 0, count = 0, loop = 1;
        float fps = 12.0f;
        if (pack_stream_anim(&G.hstage, "h/base", &first, &count, &fps, &loop)) {
            /* Most H flipbooks are authored at 12 fps, but the red-slime
             * Game Over/H loop uses its authored 84-drawing, 8.43 s cadence.
             * Always use the pack's fps; forcing 12 fps shortened its tail
             * and moved the Syasei event relative to the loop. */
            int idx = final_frame ? count - 1 : (int)(G.h_t * fps) % count;
            PackTexture t;
            /* The original CG is authored at 960x540 and shown 1:1; scaling it
             * up to cover cropped the art and blurred the pixel lines. */
            int ok = pack_stream_frame(&G.hstage, first + idx, &t);
            if (ok) {
                G.h_last_tex = t.tex;
                G.h_last_w = t.w;
                G.h_last_h = t.h;
            } else if (G.h_last_tex) {
                /* Never blink to the black clear when a streamed CG frame
                 * fails to decode (Vita memory pressure).  Hold the last
                 * authored frame until the next one is available. */
                t.tex = G.h_last_tex;
                t.w = G.h_last_w;
                t.h = G.h_last_h;
                ok = 1;
            }
            if (ok) {
                gfx_quad(t.tex, VIEW_W * 0.5f, VIEW_H * 0.5f,
                         (float)t.w, (float)t.h, 0, 0, 0, 1, 1,
                         255, 255, 255, 255);
            }
        }
    }
}

/* State_Pl_RedSlime_* phase clock shared by the full-screen CG arm and the
 * in-world engulf.  Phase starts mirror update_h's face_end/inbody_end/
 * move_end/h4_end/h5_end arithmetic. */
static void red_h_clip_at(const char **clip, float *at)
{
    const char *c = "pl/red_H0";
    float t = G.h_t;
    /* The PC controller exits H0 after one 0.24 s pass and settles in H1
     * for the rest of the three-second Face state. */
    if (G.h_phase == 0 && G.h_t >= RED_H0_END) {
        c = "pl/red_H1";
        t = G.h_t - RED_H0_END;
    }
    else if (G.h_phase == 1) { c = "pl/red_H1_1"; t = G.h_t - RED_FACE_END; }
    else if (G.h_phase == 2) {
        c = (G.pvx != 0) ? "pl/red_H3" : "pl/red_H2";
        t = G.h_t - RED_INBODY_END;
    } else if (G.h_phase == 3) { c = "pl/red_H4"; t = G.h_t - RED_MOVE_END; }
    else if (G.h_phase == 4) { c = "pl/red_H4_1"; t = G.h_t - RED_H4_END; }
    else if (G.h_phase == 5) { c = "pl/red_H5"; t = G.h_t - RED_H4_1_END; }
    else if (G.h_phase >= 6) {
        c = "pl/red_H6";
        t = G.h_t - (RED_H4_1_END + RED_H5_DUR * (float)G.red_count);
    }
    if (t < 0.0f) t = 0.0f;
    *clip = c;
    *at = t;
}

static void draw_red_h(void)
{
    const char *clip;
    float at;
    red_h_clip_at(&clip, &at);
    int tex = -1;
    float aw = 0, ah = 0;
    Stage *pstage = NULL;
    int have = player_frame(clip, at, &tex, &aw, &ah, &pstage);
    if (!have && g_player_anim_loaded) {
        /* Safety net for a phase the loader has not reached yet: upload just
         * this clip (a few sheets) rather than drawing nothing. */
        int n = pack_reload_clip_textures(&g_player_anim, clip, NULL);
        npc_diag("redh fallback clip=%s t=%.2f uploaded=%d", clip, G.h_t, n);
        have = player_frame(clip, at, &tex, &aw, &ah, &pstage);
    }
    if (have) {
        /* One scale for the whole H animation, derived from the authored
         * H0 frame instead of refitting every frame to 88% of the screen. */
        static float h_scale = 0.0f;
        if (h_scale <= 0.0f) {
            int rtex = -1;
            float rw = 0, rh = 0;
            if (player_frame("pl/red_H0", 0.0f, &rtex, &rw, &rh, NULL) &&
                rh > 0.01f)
                h_scale = (VIEW_H * 0.88f / PPU) / rh;
            else
                h_scale = 1.0f;
        }
        gfx_quad(pstage->tex[tex].tex, VIEW_W * 0.5f, VIEW_H * 0.52f,
                 aw * h_scale * PPU, ah * h_scale * PPU, 0, 0, 0, 1, 1,
                 255, 255, 255, 255);
    }
}

/* Drawing the base at the root put the whole gauge one child-offset
 * (53.6 px) too high.  The key sits at the root; the base is below it. */
static void draw_lever_gauge(float cx, float root_cy, float progress, int key_side)
{
    if (progress < 0.0f) progress = 0.0f;
    if (progress > 1.0f) progress = 1.0f;
    float waku_cy = root_cy + LEVER_GACHA_BASE_DY;
    if (G.ui_gage_ok) {
        gfx_quad(G.ui_gage_base.tex, cx, waku_cy, LEVER_GACHA_BASE_W, 28.0f,
                 0, 0, 0, 1, 1, 255, 255, 255, hud_group_a(255));
        float bw = 174.0f * progress;
        if (bw > 0.5f) {
            gfx_quad(G.ui_gage_bar.tex, cx + LEVER_GACHA_BAR_X + bw * 0.5f,
                     waku_cy + LEVER_GACHA_BAR_DY, bw, 8.0f,
                     0, 0, 0, 1, 1, 255, 255, 255, hud_group_a(255));
        }
        const PackTexture *key = &G.ui_key_base;
        if (key_side == 1) key = &G.ui_key_left;
        else if (key_side == 2) key = &G.ui_key_right;
        gfx_quad(key->tex, cx, root_cy, 121.0f, 66.0f,
                 0, 0, 0, 1, 1, 255, 255, 255, hud_group_a(255));
        return;
    }
    /* Fallback only when a pre-update data folder has no gauge art. */
    gfx_rect(cx - LEVER_GACHA_HALF_W, waku_cy - 14.0f, LEVER_GACHA_BASE_W, 28.0f,
             12, 10, 16, hud_group_a(220));
    gfx_rect(cx - 86.0f, waku_cy + 4.0f, 172.0f * progress, 8.0f,
             255, 255, 255, hud_group_a(255));
}

static float escape_gauge_cx_on_screen(float cx)
{
    float lo = LEVER_GACHA_HALF_W + 6.0f;
    float hi = VIEW_W - LEVER_GACHA_HALF_W - 6.0f;
    if (cx < lo) cx = lo;
    if (cx > hi) cx = hi;
    return cx;
}

/* The PC anchors the escape gauge 150 px left of the player, but that puts
 * it under Tatie's closeup whenever the player is near screen centre.  Keep
 * the prompt on the player's other (right) side, clear of the 513x637 portrait
 * and inside the 960 px view. */
static float escape_gauge_cx(void)
{
    float cx = sx_of(G.px) + 150.0f;
    float lo = HUD_TATIE_GAUGE_CLEAR_X + LEVER_GACHA_HALF_W + 4.0f;
    float hi = VIEW_W - LEVER_GACHA_HALF_W - 6.0f;
    if (cx < lo) cx = lo;
    if (cx > hi) cx = hi;
    return escape_gauge_cx_on_screen(cx);
}

/* The authored LevarGachaView root is the key: KeyImage sits at (0,0) and
 * EscapeGageWaku is LEVER_GACHA_BASE_DY (53.6 px) below it.  GamePhase
 * anchors that root to the player/enemy screen point, so the key stays at
 * the anchor and the base hangs below it.  The owner asked for a small
 * downward nudge from that PC root; drop the whole gauge 12 px, then keep
 * the base inside the view.  Down and saimin use the player's feet as the
 * anchor; captures use their authored GagePositon. */
static float escape_gauge_cy(float anchor_cy)
{
    float cy = anchor_cy + ESCAPE_GAUGE_DROP;
    float bottom = cy + LEVER_GACHA_BASE_DY + 14.0f;
    if (bottom > VIEW_H - 6.0f)
        cy -= bottom - (VIEW_H - 6.0f);
    float top = cy - 33.0f;
    if (top < 6.0f) cy += 6.0f - top;
    return cy;
}

/* GamePhase anchors the LevarGachaView root to the player's feet while
 * State_Pl_Down is active. */
static void draw_player_side_gauge(float progress, int key_side)
{
    float cx = escape_gauge_cx();
    float cy = escape_gauge_cy(sy_of(G.py - PL_HH));
    G.gauge_last_x = cx;
    G.gauge_last_y = cy;
    draw_lever_gauge(cx, cy, progress, key_side);
}

static void draw_hp_bar_only(void)
{
    float hpf = (float)G.hp / (float)(G.maxhp > 0 ? G.maxhp : 1);
    if (hpf < 0.0f) hpf = 0.0f;
    if (hpf > 1.0f) hpf = 1.0f;
    if (G.ui_hud_ok) {
        gfx_quad(G.ui_hud_hp_bg.tex, 131.58f, 24.28f, 249.6f, 35.96f,
                 0, 0, 0, 1, 1, 255, 255, 255, hud_group_a(255));
        if (hpf > 0.001f) {
            gfx_scissor(6.78f, 6.30f, 249.6f * hpf, 35.96f);
            gfx_quad(G.ui_hud_hp_life.tex, 6.78f + 249.6f * 0.5f, 24.28f,
                     249.6f, 35.96f, 0, 0, 0, 1, 1,
                     255, 255, 255, hud_group_a(255));
            gfx_scissor_reset();
        }
        gfx_quad(G.ui_hud_hp_frame.tex, 133.64f, 36.26f, 250.65f, 71.93f,
                 0, 0, 0, 1, 1, 255, 255, 255, hud_group_a(255));
    } else {
        gfx_rect(20, 18, 260, 22, 12, 12, 16, hud_group_a(200));
        gfx_rect(22, 20, 256 * hpf, 18, 220, 60, 80, hud_group_a(255));
        gfx_text(24, 46, "HP", 1.6f, 255, 255, 255, hud_group_a(220));
        char buf[64];
        snprintf(buf, sizeof(buf), "%d/%d", G.hp, G.maxhp);
        gfx_text(200, 46, buf, 1.4f, 230, 230, 230, hud_group_a(200));
    }
}

static void draw_bullets(void);

/* Owner-requested presentation (not a PC behavior): the old pass started a
 * hard scissored foreground lip at 18% of the pair's artwork height, which
 * cut a visible horizontal line through the capture.  Keep that lip position,
 * but start the foreground as a near-transparent veil and ramp to full opacity
 * over the feather below it. */
#define CAPTURE_FG_GHOST_ALPHA 54
#define CAPTURE_FG_OVERLAP 0.18f
#define CAPTURE_FG_FEATHER 0.22f

/* Shared foreground veil for every in-world capture pair.  pair_bottom is the
 * screen-space bottom of the authored pair drawing and pair_dh is its world
 * height.  The veil starts near-transparent over the pair and becomes fully
 * opaque at the authored lower lip, so the foreground stays present without a
 * hard horizontal cut. */
static void draw_capture_foreground_veil(float pair_bottom, float pair_dh)
{
    float lip_y = pair_bottom - pair_dh * CAPTURE_FG_OVERLAP * PPU;
    float fade_y = lip_y - pair_dh * CAPTURE_FG_FEATHER * PPU;
    if (fade_y < 0.0f) fade_y = 0.0f;
    draw_stage_foreground_fade(CAPTURE_FG_GHOST_ALPHA, 255, fade_y, lip_y);
}

/* PC GamePhase IsLeverGacha with the player in State_Pl_Fuck composites the
 * magnified actor layers over the live stage.  Reproduce that pass with the
 * normal stage renderer: the stage, foreground and actor layers all use the
 * 1.35 close-up camera.  The foreground is drawn opaque behind the pair and
 * again as a fading veil over it, so it remains present and merges into the
 * full foreground at the lower lip instead of clipping abruptly. */
static void draw_world_capture(void)
{
    if (G.h_enemy < 0 || G.h_enemy >= G.nenemies) return;
    Enemy *e = &G.enemies[G.h_enemy];

    float p = G.h_zoom_t / 0.5f;
    if (p < 0.0f) p = 0.0f;
    if (p > 1.0f) p = 1.0f;
    p = p * p * (3.0f - 2.0f * p);   /* DOTween-style eased zoom */
    float zoom = 1.0f + p;          /* 2.7 -> 1.35 orthographic */

    float old_camx = G.camx, old_camy = G.camy, old_ppu = g_ppu;
    float cam_off_x = 0.0f, cam_off_y = 0.0f;
    if (G.h_world != 2)
        capture_camera_offset(G.h_enemy_id, e->dir, &cam_off_x, &cam_off_y);
    /* FuckStart retargets the main camera directly at CameraPostion.  The
     * authored H drawing contains both characters, so there is no separate
     * player transform to include in the framing. */
    /* The close-up scales the ground and foreground with the actors.  Keeping
     * all three on one camera makes the capture sit on the walkway behind the
     * foreground lip instead of looking pasted over a different zoom level. */
    G.camx = e->x + cam_off_x;
    G.camy = e->y + cam_off_y;
    g_ppu = PPU_BASE * zoom;
    /* GamePhase uses the authored GagePositon for a Fuck capture, projected
     * with the close-up camera; remember its screen point before restoring
     * the gameplay camera so the gauge does not jump to the pinned player. */
    float gage_off_x, gage_off_y;
    capture_gauge_offset(G.h_enemy_id, e->dir, &gage_off_x, &gage_off_y);
    float gage_cx = escape_gauge_cx_on_screen(sx_of(e->x + gage_off_x));
    float gage_anchor_y = sy_of(e->y + gage_off_y);
    draw_stage();
    draw_web_barriers();   /* PC Character 0, below foreground and actors */
    draw_stage_foreground();
    draw_enemies();
    /* Every authored world-capture drawing already contains both characters
     * (tentacle, frog, slime, WhiteMon, spider, boss 2 and fake Udonge).  The
     * downed/State_Pl_Fuck player drawing is therefore never composited over
     * the capture animation; doing so showed a second Udonge over the pair. */

    /* Foreground presence without a hard cut.  The authored foreground is
     * drawn opaque behind the pair; this pass redraws it over the pair as a
     * near-transparent veil, then ramps to full opacity at the same lower lip
     * the old scissor used.  Transparent texels do nothing, so the archway and
     * roots stay present only where the foreground actually exists, and the
     * feather removes the old horizontal cut. */
    float pair_at = e->anim_t;
    const char *pair_clip = enemy_anim_clip(e, &pair_at);
    int pair_tex = -1;
    float pair_aw = 0.0f, pair_ah = 0.0f;
    float pair_dh = (e->h > 0.01f) ? e->h : 0.9f;
    if (pair_clip[0] &&
        enemy_frame(e, pair_clip, pair_at, &pair_tex, &pair_aw, &pair_ah) &&
        pair_ah > 0.01f) {
        pair_dh = pair_ah * e->art_sy;
    }
    float pair_bottom = sy_of(e->y - pair_dh * 0.5f);
    draw_capture_foreground_veil(pair_bottom, pair_dh);
    /* The authored GagePositon can sit behind the lower foreground veil.
     * Anchor the prompt above that veil lip as well as above its own point. */
    float fg_lip = pair_bottom - pair_dh * CAPTURE_FG_OVERLAP * PPU;
    float gage_cy = escape_gauge_cy(fminf(gage_anchor_y, fg_lip));

    G.camx = old_camx;
    G.camy = old_camy;
    g_ppu = old_ppu;

    draw_hp_bar_only();
    /* WhiteMon, the spider and fake Udonge set GameOverCngFlg before the
     * break is processed, so GamePhase returns before hiding LevarGachaView
     * and the gauge stays frozen.  Boss 2 sets LeverGachaBreakFlg first, so
     * its gauge is hidden by the break branch. */
    if (!G.h_break || G.h_enemy_id == 10 || G.h_enemy_id == 11 ||
        (G.h_enemy_id >= 13 && G.h_enemy_id <= 15)) {
        float prog = (float)G.h_presses /
                     (float)(G.h_need > 0 ? G.h_need : 1);
        G.gauge_last_x = gage_cx;
        G.gauge_last_y = gage_cy;
        draw_lever_gauge(gage_cx, gage_cy, prog, G.gauge_key_side);
    }
}

static void draw_h_scene(void)
{
    if (G.h_world == 1 || G.h_world == 2) {
        /* World captures keep the stage resident; if a prior reload failed,
         * still paint the black capture backdrop instead of leaving the last
         * stage frame on screen. */
        if (G.loaded) draw_world_capture();
        else gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
        return;
    }
    if (G.h_world == 3) {
        /* In-world red-slime engulf: the stage stays on screen and the
         * player's red_H drawing replaces her sprite.  GamePhase shows the
         * shared lever gauge during the H0 Face state only, anchored to the
         * serialized Player/FuckGagePoint. */
        gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
        draw_red_h_world();
        draw_hp_bar_only();
        if (G.h_active && !G.h_break && G.h_phase == 0) {
            float gx = escape_gauge_cx_on_screen(
                sx_of(G.px + (float)G.facing * RED_GAGE_X));
            float gy = escape_gauge_cy(sy_of(G.py - PL_HH + RED_GAGE_Y));
            float prog = (float)G.h_presses /
                         (float)(G.h_need > 0 ? G.h_need : 1);
            G.gauge_last_x = gx;
            G.gauge_last_y = gy;
            draw_lever_gauge(gx, gy, prog, G.gauge_key_side);
        }
        return;
    }
    /* The PC capture scene is the authored CG alone: no dim layer, no
     * English mash prompt and no invented gauge across the bottom. */
    gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
    if (G.h_id == 8) draw_red_h();
    else draw_h_image(0);
    if (G.h_id != 8 && G.h_active &&
        (!G.h_break || (G.h_id >= 13 && G.h_id <= 15))) {
        float prog = (float)G.h_presses /
                     (float)(G.h_need > 0 ? G.h_need : 1);
        /* Full-screen H CGs have no world player projection.  Use the
         * prefab's own GameUIView/LeverGachaUI default root instead of an
         * invented lower-right anchor.  This does not move the world
         * LevarGachaView that saimin later reads. */
        draw_lever_gauge(LEVER_GACHA_DEFAULT_X, LEVER_GACHA_DEFAULT_Y, prog,
                         G.gauge_key_side);
    }
}

/* UdongeAttack / shot muzzle flash.  The authored prefab's 247x244 frames
 * are at 100 PPU, scaled .5 and alpha .533333; the same transform is the
 * 0.25-radius shotAttackPostion hit circle. */
/* PC UdongeAttack's Atk_Eff clip: 15 sprite samples at 60 Hz over .233 s.
 * The serialized PPtr curve picks Attackeffect_0..6 in this exact order. */
static const unsigned char ATTACK_EFFECT_FRAME[15] = {
    0, 1, 2, 3, 4, 3, 4, 3, 4, 3, 4, 3, 5, 6, 6
};

/* PC UdongeAttack has a Point Light 2D child behind the sprite.  Its soft
 * circle is part of the lighting pass, so it is occluded by Udonge's body and
 * hand; the Attackeffect_0 sprite is on the Bullet layer and draws over her.
 * Keep the two passes separate instead of drawing the glow over the hand. */
static void draw_attack_glow(float x, float y, float remaining)
{
    GLuint tex = gfx_glow_texture();
    if (remaining <= 0.0f || !tex) return;
    float elapsed = 0.233333f - remaining;
    float k = 1.0f - elapsed / 0.233333f;
    if (k < 0.0f) k = 0.0f;
    /* The measured PC frame is a soft pink circle about twice the star
     * diameter; the body covers its left half, as on PC. */
    float glow = (160.0f + 40.0f * k) * PPU / 100.0f;
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    gfx_quad(tex, x, y, glow, glow, 0, 0, 0, 1, 1,
             255, 190, 225, (unsigned char)(190.0f * k));
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

/* The authored star is drawn after the player.  A small additive halo gives it
 * the slight bloom visible on PC without turning it into the big light circle. */
static void draw_attack_star(float x, float y, float remaining, int flip)
{
    if (remaining <= 0.0f || !G.ui_attack_effect_ok ||
        !G.ui_attack_effect.tex) return;
    /* The prefab draws the authored 247x244 sprite at localScale .5 under
     * SpriteRenderer alpha .5333.  Use the full PC frame, not the trimmed
     * 115x107 crop from the older extraction. */
    float elapsed = 0.233333f - remaining;
    int sample = (int)floorf(elapsed * 60.0f);
    if (sample < 0) sample = 0;
    if (sample > 14) sample = 14;
    int frame = ATTACK_EFFECT_FRAME[sample];
    float u0 = (float)frame / 7.0f;
    float u1 = (float)(frame + 1) / 7.0f;
    if (flip) { float t = u0; u0 = u1; u1 = t; }
    GLuint glow_tex = gfx_glow_texture();
    if (glow_tex) {
        float k = 1.0f - elapsed / 0.233333f;
        if (k < 0.0f) k = 0.0f;
        float halo = (88.0f + 12.0f * k) * PPU / 100.0f;
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        gfx_quad(glow_tex, x, y, halo, halo, 0, 0, 0, 1, 1,
                 255, 225, 240, (unsigned char)(70.0f * k));
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    gfx_quad(G.ui_attack_effect.tex, x, y,
             247.0f * 0.5f, 244.0f * 0.5f, 0, u0, 0, u1, 1,
             255, 255, 255, 136);
}

/* Stage-select keeps its approved single-pass draw: the hub is a protected
 * system and its effect was reviewed in that order.  Gameplay uses the split
 * glow/star path below. */
static void draw_attack_effect(float x, float y, float remaining, int flip)
{
    if (remaining <= 0.0f || !G.ui_attack_effect_ok ||
        !G.ui_attack_effect.tex) return;
    float elapsed = 0.233333f - remaining;
    int sample = (int)floorf(elapsed * 60.0f);
    if (sample < 0) sample = 0;
    if (sample > 14) sample = 14;
    int frame = ATTACK_EFFECT_FRAME[sample];
    float u0 = (float)frame / 7.0f;
    float u1 = (float)(frame + 1) / 7.0f;
    if (flip) { float t = u0; u0 = u1; u1 = t; }
    if (G.ui_effect_glow.tex) {
        float k = 1.0f - elapsed / 0.233333f;
        if (k < 0.0f) k = 0.0f;
        float glow = (145.0f + 55.0f * k) * PPU / 100.0f;
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        gfx_quad(G.ui_effect_glow.tex, x, y, glow, glow, 0, 0, 0, 1, 1,
                 255, 205, 225, (unsigned char)(135.0f * k));
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    gfx_quad(G.ui_attack_effect.tex, x, y,
             247.0f * 0.5f, 244.0f * 0.5f, 0, u0, 0, u1, 1,
             255, 255, 255, 136);
}

static void draw_attack_muzzle(void)
{
    draw_attack_star(sx_of(G.muzzle_x), sy_of(G.muzzle_y),
                     G.muzzle_t, G.muzzle_flip);
}

/* Deterministic per-particle randomness for the Enemy紫Shot cloud; the PC
 * particle system randomizes each puff's cell, rotation and speed. */
static float orb_random(unsigned int n)
{
    n ^= n >> 16;
    n *= 0x7feb352du;
    n ^= n >> 15;
    n *= 0x846ca68bu;
    n ^= n >> 16;
    return (float)(n & 0x00ffffffu) / 16777216.0f;
}

/* Unity AnimationCurve with exactly two keys.  The serialized in/out slopes
 * are tangents, so evaluating the curve linearly loses the authored ease. */
static float e7_curve2(float u, float v0, float m0, float v1, float m1)
{
    if (u <= 0.0f) return v0;
    if (u >= 1.0f) return v1;
    float t2 = u * u, t3 = t2 * u;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * v0 +
           (t3 - 2.0f * t2 + u) * m0 +
           (-2.0f * t3 + 3.0f * t2) * v1 +
           (t3 - t2) * m1;
}

/* ParticleSystem frameOverTime is normalized over the eight columns of the
 * row selected by rowIndex.  Single-curve mode multiplies the evaluated
 * curve by scalar; Two Curves picks a random value between min and max. */
static int e7_frame_curve(float u, float m0, float m1, float scalar)
{
    float v = e7_curve2(u, 0.0f, m0, 1.0f, m1) * scalar;
    if (v < 0.0f) v = 0.0f;
    if (v > 0.9999f) v = 0.9999f;
    return (int)(v * 8.0f);
}

static int e7_frame_two_curves(float u, float min_scalar, float max_scalar,
                               float r)
{
    float lo = e7_curve2(u, 0.2f, 0.0f, 1.0f, 0.0f) * min_scalar;
    float hi = e7_curve2(u, 0.0f, 0.2002167f, 1.0f, 1.5755967f) *
               max_scalar;
    float v = lo + (hi - lo) * r;
    if (v < 0.0f) v = 0.0f;
    if (v > 0.9999f) v = 0.9999f;
    return (int)(v * 8.0f);
}

/* Gradient helpers for the serialized Enemy7 ColorModules.  The authored
 * keys are not normalized in file order, so callers pass them sorted. */
static float e7_alpha_at(const float *at, const float *av, int n, float u)
{
    if (u <= at[0]) return av[0];
    for (int i = 1; i < n; i++) {
        if (u <= at[i]) {
            float k = (u - at[i - 1]) / (at[i] - at[i - 1]);
            return av[i - 1] + (av[i] - av[i - 1]) * k;
        }
    }
    return av[n - 1];
}

static void e7_rgb_at(const float *ct, const float *rgb, int n, float u,
                      unsigned char *r, unsigned char *g, unsigned char *b)
{
    int i = 1;
    while (i < n - 1 && u > ct[i]) i++;
    float k = 0.0f;
    if (u > ct[i - 1] && ct[i] > ct[i - 1])
        k = (u - ct[i - 1]) / (ct[i] - ct[i - 1]);
    if (k < 0.0f) k = 0.0f;
    if (k > 1.0f) k = 1.0f;
    *r = (unsigned char)(255.0f *
         (rgb[(i - 1) * 3] + (rgb[i * 3] - rgb[(i - 1) * 3]) * k));
    *g = (unsigned char)(255.0f *
         (rgb[(i - 1) * 3 + 1] + (rgb[i * 3 + 1] - rgb[(i - 1) * 3 + 1]) * k));
    *b = (unsigned char)(255.0f *
         (rgb[(i - 1) * 3 + 2] + (rgb[i * 3 + 2] - rgb[(i - 1) * 3 + 2]) * k));
}

/* ParticleSystemRenderer.maxParticleSize is a fraction of the viewport
 * (Unity manual), not a world-space size: 0.5 = 270 px on this 540 px
 * canvas, 1.0 = the full height. */
static float cap_particle_px(float size_px, float viewport_fraction)
{
    float cap = viewport_fraction * (float)VIEW_H;
    return size_px > cap ? cap : size_px;
}

/* Stage3_UdongePopPoint's authored UdonPopEffect.  The serialized hierarchy
 * is UdonPopEffect (scale 0.54) with BigGlow, Particles and Sparkles children.
 * Particle System Scaling Mode is Hierarchy, so that 0.54 scales every child
 * size/speed/radius; Sparkles adds its own 2.3 local scale.  Materials:
 * UdonPopEffect/Particles = atlas_big_modular_AB (white 8x8 atlas, rows 5/4),
 * Sparkles = atlas_big_purple (purple 8x8 atlas, row 2), BigGlow = glow.
 * Start colours are the serialized maxColor: dark blue (16,16,64) for the
 * two shard systems and purple (186,0,255) for BigGlow.  Renderers use
 * alpha blending, not additive blending. */
static void draw_pop_burst(float px, float py, float age)
{
    GLuint modular = G.ui_effect_modular.tex ? G.ui_effect_modular.tex
                                             : G.ui_effect_intro.tex;
    GLuint purple = G.ui_effect_intro.tex;
    const float base = 0.54f;
    const float sparkle = base * 2.3f;
    static const float pat[4] = {0.0f, 0.093990f, 0.917220f, 1.0f};
    static const float pav[4] = {0.0f, 1.0f, 1.0f, 0.0f};
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    /* BigGlow is the backmost layer: one .25 s purple glow, size 6.5 at the
     * 0.54 hierarchy scale. */
    if (age < 0.25f && G.ui_effect_glow.tex) {
        float u = age / 0.25f;
        float a = u < 0.01566f ? 1.0f : (1.0f - u) / 0.98434f;
        float sz = cap_particle_px(6.5f * base * PPU, 0.5f);
        gfx_quad(G.ui_effect_glow.tex, sx_of(px), sy_of(py), sz, sz, 0,
                 0, 0, 1, 1, 186, 0, 255,
                 (unsigned char)(a * 255.0f));
    }

    if (modular) {
        /* UdonPopEffect: 25-35, .30 s, speed 5-8, size 1.5, row 5. */
        int n = 25 + (int)(orb_random(0xa000u) * 11.0f);
        if (n > 35) n = 35;
        for (int k = 0; k < n; k++) {
            unsigned int key = 0x9e3779b9u * (unsigned int)k + 0xa000u;
            float life = 0.30f;
            if (age >= life) continue;
            float u = age / life;
            float dir = 2.0f * (float)M_PI * orb_random(key + 1u);
            float spd = (5.0f + 3.0f * orb_random(key + 2u)) * base;
            float rad = 0.30f * base * sqrtf(orb_random(key + 3u));
            float sz = 1.5f * base * PPU;
            float rot = 2.0f * (float)M_PI * orb_random(key + 6u);
            sz = cap_particle_px(sz, 0.5f);
            int frame = (int)(u * 7.999f);
            if (frame < 0) frame = 0;
            if (frame > 7) frame = 7;
            unsigned char a = (unsigned char)(255.0f *
                               e7_alpha_at(pat, pav, 4, u));
            gfx_quad(modular,
                     sx_of(px + cosf(dir) * (rad + spd * age)),
                     sy_of(py + sinf(dir) * (rad + spd * age)),
                     sz, sz, rot, frame / 8.0f, 5.0f / 8.0f,
                     (frame + 1) / 8.0f, 6.0f / 8.0f, 16, 16, 64, a);
        }
        /* Particles: 15-25, .50 s, speed 1-14, size 1.7, row 4. */
        n = 15 + (int)(orb_random(0xb000u) * 11.0f);
        if (n > 25) n = 25;
        for (int k = 0; k < n; k++) {
            unsigned int key = 0x85ebca6bu * (unsigned int)k + 0xb000u;
            float life = 0.50f;
            if (age >= life) continue;
            float u = age / life;
            float dir = 2.0f * (float)M_PI * orb_random(key + 1u);
            float spd = (1.0f + 13.0f * orb_random(key + 2u)) * base;
            float rad = 0.30f * base * sqrtf(orb_random(key + 3u));
            float sz = 1.7f * base * (1.0f - 0.492308f * u) * PPU;
            float rot = 2.0f * (float)M_PI * orb_random(key + 6u);
            sz = cap_particle_px(sz, 0.5f);
            int frame = (int)(u * 7.999f);
            if (frame < 0) frame = 0;
            if (frame > 7) frame = 7;
            unsigned char a = (unsigned char)(255.0f *
                               e7_alpha_at(pat, pav, 4, u));
            gfx_quad(modular,
                     sx_of(px + cosf(dir) * (rad + spd * age)),
                     sy_of(py + sinf(dir) * (rad + spd * age)),
                     sz, sz, rot, frame / 8.0f, 4.0f / 8.0f,
                     (frame + 1) / 8.0f, 5.0f / 8.0f, 16, 16, 64, a);
        }
    }

    /* Sparkles: 15, .10-.35 s, speed 0-11, size .5-.8, row 2 of
     * atlas_big_purple (effect_intro_purple.png); white -> magenta -> purple. */
    if (purple) {
        static const float sct[3] = {0.485538f, 0.722591f, 0.979934f};
        static const float srgb[9] = {1.0f, 1.0f, 1.0f,
                                      1.0f, 0.0f, 1.0f,
                                      0.243137f, 0.0f, 1.0f};
        static const float sat[3] = {0.0f, 0.890356f, 0.894949f};
        static const float sav[3] = {1.0f, 1.0f, 0.0f};
        for (int k = 0; k < 15; k++) {
            unsigned int key = 0xc2b2ae35u * (unsigned int)k + 0xc000u;
            float life = 0.10f + 0.25f * orb_random(key + 1u);
            if (age >= life) continue;
            float u = age / life;
            float dir = 2.0f * (float)M_PI * orb_random(key + 2u);
            float spd = 11.0f * orb_random(key + 3u) * sparkle;
            float rad = 0.65f * sparkle * sqrtf(orb_random(key + 4u));
            float sz = (0.5f + 0.3f * orb_random(key + 5u)) * sparkle *
                       e7_curve2(u, 1.0f, 0.0f, 0.508772f, -0.795597f) * PPU;
            float ft = 0.718562f + 0.281438f * u;
            sz = cap_particle_px(sz, 0.5f);
            int frame = (int)(ft * 8.0f);
            if (frame < 0) frame = 0;
            if (frame > 7) frame = 7;
            unsigned char r, g, b;
            e7_rgb_at(sct, srgb, 3, u, &r, &g, &b);
            unsigned char a = (unsigned char)(255.0f *
                               e7_alpha_at(sat, sav, 3, u));
            gfx_quad(purple,
                     sx_of(px + cosf(dir) * (rad + spd * age)),
                     sy_of(py + sinf(dir) * (rad + spd * age)),
                     sz, sz, 0, frame / 8.0f, 2.0f / 8.0f,
                     (frame + 1) / 8.0f, 3.0f / 8.0f, r, g, b, a);
        }
    }
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

static void draw_pop_effect(void)
{
    for (int i = 0; i < POP_EFFECT_SLOTS; i++) {
        if (G.pop_t[i] <= 0.0f) continue;
        draw_pop_burst(G.pop_x[i], G.pop_y[i], 0.50f - G.pop_t[i]);
    }
}

static void draw_bullets(void)
{
    for (int i = 0; i < G.nbullets; i++) {
        Bullet *b = &G.bullets[i];
        if (!b->friendly && b->kind == 7 &&
            G.ui_effect_intro.tex && G.ui_effect_modular.tex) {
            /* Enemy紫Shot is two serialized particle systems with different
             * materials:
             *   root ball  PSR 289 -> atlas_big_purple
             *              (1024x1024 purple atlas = effect_intro_purple.png)
             *   Smoke child PSR 288 -> atlas_big_modular_AB
             *              (white 1024x1024 atlas = effect_modular.png)
             * The particle start colours tint each sheet.  Using
             * enemy7_orb.png for the ball and fire_pixel_purple glyphs for
             * the smoke gave the two halves unrelated artwork scales, which
             * is why their ratio never matched the PC even though the
             * serialized sizes were right.
             *
             * Smoke samples row 3 of its atlas via TextureSheetAnimation:
             * 35/s, .4-.55 s, size 2.4-2.8, speed 0-1, gravity -2 (rising),
             * alpha 0->1->0 purple/gray. */
            GLuint smoke_tex = G.ui_effect_modular.tex;
            float smoke_row = 3.0f;
            float smoke_v0 = smoke_row / 8.0f;
            float smoke_v1 = (smoke_row + 1.0f) / 8.0f;
            static const float sm_ct[3] = {0.0f, 0.174478f, 0.621914f};
            static const float sm_rgb[9] = {1.0f, 0.0f, 1.0f,
                                            0.333333f, 0.0f, 0.913725f,
                                            0.219608f, 0.223529f, 0.250980f};
            static const float sm_at[4] = {0.020126f, 0.402685f,
                                           0.615594f, 1.0f};
            static const float sm_av[4] = {0.0f, 1.0f, 1.0f, 0.0f};
            if (smoke_tex) {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            int sfirst = (int)floorf((b->age - 0.55f) * 35.0f);
            if (sfirst < 0) sfirst = 0;
            int slast = (int)floorf(b->age * 35.0f);
            for (int k = sfirst; k <= slast; k++) {
                unsigned int key = (unsigned int)i * 0x27d4eb2du +
                                   (unsigned int)k * 0xc2b2ae35u + 0x7000u;
                float life = 0.40f + 0.15f * orb_random(key + 1u);
                float age = b->age - (float)k * (1.0f / 35.0f);
                if (age < 0.0f || age > life) continue;
                float u = age / life;
                /* Hierarchy scaling: the authored 2.4-2.8 start size is
                 * multiplied by the prefab root's 0.7 scale.  Size over life
                 * is the serialized two-key curve, not a linear stand-in.
                 * ParticleSystemRenderer.maxParticleSize is a fraction of
                 * the viewport (1 = full screen), NOT a one-world-unit clamp;
                 * clamping here made every puff 100 px and removed the
                 * authored growth. */
                float sz_start = 2.4f + 0.4f * orb_random(key + 2u);
                float sz = sz_start * 0.70f *
                           e7_curve2(u, 0.6151018f, 0.0774159f,
                                     1.0f, 0.5777776f) * PPU;
                /* Smoke's serialized cone (type 4, angle 6) is fixed in the
                 * bullet root.  BomBulletView.spriteRotaFlg is false in the
                 * prefab, so that root keeps its authored orientation, which
                 * maps local +Z to world -X.  Scaling mode Hierarchy also
                 * scales the 0-1 start speed by the root's 0.7. */
                float dir = (float)M_PI +
                            (orb_random(key + 3u) * 2.0f - 1.0f) *
                            (6.0f * (float)M_PI / 180.0f);
                float spd = orb_random(key + 4u) * 0.70f;
                float rise = 0.5f * 9.81f * 2.0f * age * age;
                /* Smoke is a world-space child (moveWithTransform).  Its
                 * puffs stay where they were emitted, so evaluate them at
                 * the projectile position from each particle's birth time,
                 * never at the projectile's current transform. */
                float ex = b->x - b->vx * age;
                float ey = b->y - b->vy * age;
                /* VelocityModule: local X/Y random -0.2..0.2. */
                ex += (orb_random(key + 5u) * 0.4f - 0.2f) * 0.70f * age;
                ey += (orb_random(key + 6u) * 0.4f - 0.2f) * 0.70f * age;
                unsigned char r, g, bb;
                e7_rgb_at(sm_ct, sm_rgb, 3, u, &r, &g, &bb);
                unsigned char a = (unsigned char)(255.0f *
                                   e7_alpha_at(sm_at, sm_av, 4, u));
                /* frameOverTime is Two Curves: max 0->1 (slopes .2002167,
                 * 1.5755967), min .2->1.  Each particle picks a random blend
                 * between the evaluated curves. */
                int frame = e7_frame_two_curves(u, 0.9999f, 0.9999f,
                                                orb_random(key + 7u));
                gfx_quad(smoke_tex,
                         sx_of(ex + cosf(dir) * spd * age),
                         sy_of(ey + sinf(dir) * spd * age + rise),
                         sz, sz, 0, frame / 8.0f, smoke_v0,
                         (frame + 1) / 8.0f, smoke_v1, r, g, bb, a);
            }
            }
            /* Enemy紫Shot (PID 274): 26.3/s, .3-.4 s, size 2.25-2.5,
             * speed 0-1, gravity -2, whole 8x8 atlas, renderer max 1. */
            static const float ct[3] = {0.0f, 0.458633f, 0.997710f};
            static const float rgb[9] = {1.0f, 1.0f, 1.0f,
                                         1.0f, 0.0f, 1.0f,
                                         0.372549f, 0.098039f, 1.0f};
            static const float at[2] = {0.0f, 1.0f};
            static const float av[2] = {0.0f, 1.0f};
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            int first = (int)floorf((b->age - 0.40f) * 26.3f);
            if (first < 0) first = 0;
            int last = (int)floorf(b->age * 26.3f);
            for (int k = first; k <= last; k++) {
                unsigned int key = (unsigned int)i * 0x9e3779b9u +
                                   (unsigned int)k * 0x85ebca6bu;
                float life = 0.30f + 0.10f * orb_random(key + 1u);
                float age = b->age - (float)k * (1.0f / 26.3f);
                if (age < 0.0f || age > life) continue;
                float u = age / life;
                float start = 2.25f + 0.25f * orb_random(key + 2u);
                float sz = start * 0.70f * (0.353846f + 0.646154f * u);
                /* Renderer.maxParticleSize is a fraction of the viewport
                 * (Unity manual), not a world-space clamp.  PID 274 serializes
                 * 1.0, i.e. a 540 px cap on this screen, so the authored
                 * 1.575-1.75 world-unit ball is never clamped.  The old
                 * 1.0-world clamp shrank the ball to 100 px and made the
                 * 96 px smoke trail look oversized against it. */
                if (sz * PPU > (float)VIEW_H) sz = (float)VIEW_H / PPU;
                sz *= PPU;
                /* PID 274 frameOverTime is a single 0 -> 1 curve with
                 * start slope 2, end slope 0 and scalar .234375.  It covers
                 * only the first 15 cells of the 8x8 whole-sheet atlas, not a
                 * 0 -> 1 sweep to the crescent cells. */
                int frame = (int)(e7_curve2(u, 0.0f, 2.0f, 1.0f, 0.0f) *
                                  0.234375f * 63.999f);
                if (frame < 0) frame = 0;
                if (frame > 63) frame = 63;
                int col = frame % 8, row = frame / 8;
                /* Whole Sheet is row-major, left-to-right then top-to-bottom.
                 * gfx_quad puts v0 on the top vertex and textures are uploaded
                 * with the PNG's row 0 at v=0, so row/8 samples that same row
                 * upright; no Unity-style V flip is applied here. */
                float u0 = col / 8.0f;
                float u1 = (col + 1) / 8.0f;
                float v0 = row / 8.0f;
                float v1 = (row + 1) / 8.0f;
                float dir = 2.0f * (float)M_PI * orb_random(key + 4u);
                float spd = orb_random(key + 5u);
                /* Enemy紫Shot has moveWithTransform 0 (Local): every orb
                 * particle stays on the projectile root, so the visible
                 * attack ball is one clustered sprite.  Only the Smoke child
                 * (moveWithTransform 1, World) leaves the trail behind. */
                float sx = b->x;
                float sy = b->y;
                float rise = 0.5f * 9.81f * 2.0f * age * age;
                /* VelocityModule: random -0.1..0.1 on X/Y. */
                float ox = sx + cosf(dir) * spd * age +
                           (orb_random(key + 6u) * 0.2f - 0.1f) * 0.70f * age;
                float oy = sy + sinf(dir) * spd * age + rise +
                           (orb_random(key + 7u) * 0.2f - 0.1f) * 0.70f * age;
                unsigned char r, g, bb;
                e7_rgb_at(ct, rgb, 3, u, &r, &g, &bb);
                unsigned char a = (unsigned char)(255.0f *
                                   e7_alpha_at(at, av, 2, u));
                /* RotationModule is disabled in Enemy紫Shot. */
                gfx_quad(G.ui_effect_intro.tex, sx_of(ox), sy_of(oy),
                         sz, sz, 0, u0, v0, u1, v1,
                         r, g, bb, a);
            }
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            continue;
        }
        if (!b->friendly && b->kind == 7) {
            /* Fallback only for a data folder without the authored atlases. */
            float pulse = 1.0f + 0.08f * sinf(b->age * 18.0f);
            float size = 0.38f * PPU * pulse;
            gfx_quad(gfx_orb_texture(), sx_of(b->x), sy_of(b->y),
                     size, size, 0, 0, 0, 1, 1, 255, 255, 255, 255);
            continue;
        }
        const char *clip = b->friendly ? "bullet/udonge" : "bullet/white";
        if (!b->friendly) {
            if (b->kind == 3) clip = "bullet/red";
            else if (b->kind == 4) clip = "bullet/web";
            else if (b->kind == 5) clip = "bullet/thread";
            else if (b->kind == 6 || b->kind == 8) clip = "bullet/white_air";
            else if (b->kind == 9) clip = "bullet/white";
        }
        int tex = -1;
        float aw = 0, ah = 0;
        int have = 0;
        Stage *bown = &g_actors;
        if (!b->friendly && b->kind == 3 && g_ball9_loaded) {
            if (b->landed) {
                float el = 1.64f - b->land_t;
                if (el < 0.64f)
                    have = actor_frame_in(&g_ball9, "e9/ball_ground", el,
                                          &tex, &aw, &ah);
                else
                    have = actor_frame_in(&g_ball9, "e9/ball_miss", el - 0.64f,
                                          &tex, &aw, &ah);
            } else {
                have = actor_frame_in(&g_ball9, "e9/ball", b->age,
                                      &tex, &aw, &ah);
            }
            if (have) bown = &g_ball9;
        }
        if (!have && !b->friendly && g_shot2_loaded) {
            const char *native_clip = NULL;
            float frame_t = b->age;
            if (b->kind == 4) native_clip = "e12/hobaku";
            else if (b->kind == 5) native_clip = "e11/thread";
            else if (b->kind == 6)
                native_clip = b->landed ? "e10/shot_air_ground"
                                        : "e10/shot_air";
            else if (b->kind == 8)
                native_clip = b->landed ? "e10/shot_air_zannyo_ground"
                                        : "e10/shot_air_zannyo";
            else if (b->kind == 9)
                native_clip = (b->vy == 8.0f) ? "e10/shot_zannyo"
                                              : "e10/shot";
            if ((b->kind == 6 || b->kind == 8) && b->landed)
                frame_t = 1.0f - b->land_t;   /* tyakudan starts at 0 */
            if (native_clip) {
                have = actor_frame_in(&g_shot2, native_clip, frame_t,
                                      &tex, &aw, &ah);
                if (have) bown = &g_shot2;
            }
        }
        if (!have) have = actor_frame(clip, b->age, &tex, &aw, &ah);
        float bscale = 1.0f;
        if (!b->friendly && b->kind == 4) {
            bscale = boss2_hobaku_scale(b->age);
            if (bscale <= 0.001f) continue;
        }
        /* The WhiteMon prefab sprites use off-centre pivots.  The native
         * frames are cropped around the canvas centre, so draw the quad at
         * the transform plus (0.5 - pivot) * the authored 4.16x1.72 canvas;
         * centring it on the transform put the mouth drawing and the air
         * shot visibly to the wrong side. */
        float dox = 0.0f, doy = 0.0f;
        if (!b->friendly) {
            if (b->kind == 9) {
                if (b->vy == 8.0f) {
                    dox = 0.04f * 4.16f;   /* WhiteMonBullet_ZAir pivot .46 */
                    doy = 0.412f * 1.72f;  /* pivot .088 */
                } else {
                    dox = 0.40f * 4.16f;   /* WhiteMonBullet pivot .10 */
                    doy = -0.08f * 1.72f;  /* pivot .58 */
                }
            } else if (b->kind == 6) {
                dox = -0.35f * 4.16f;      /* WhiteMonBullet_Air pivot .85 */
                doy = 0.43f * 1.72f;       /* pivot .07 */
            } else if (b->kind == 8) {
                dox = 0.04f * 4.16f;       /* WhiteMonBullet_ZAir pivot .46 */
                doy = 0.412f * 1.72f;      /* pivot .088 */
            }
        }
        /* State_WhiteMon_Shot copies the monster's localScale to both the main
         * and 残尿 prefabs, so the shot drawings mirror with the firing side.
         * The actor was already mirrored but these three drawings were not.
         * Mirror around the bullet transform, including the off-centre pivot. */
        int bmirror = 0;
        if (!b->friendly && b->dir < 0 &&
            (b->kind == 6 || b->kind == 8 || b->kind == 9))
            bmirror = 1;
        if (bmirror) dox = -dox;
        if (have && bown->tex && tex >= 0 && tex < bown->ntex) {
            float angle = 0.0f;
            /* Boss2Bullet and WhiteMonBulletAir have no rotation code; their
             * authored drawings stay upright.  Rotating them by velocity made
             * the thread and liquid shots visibly wrong. */
            if (!b->landed && b->kind != 3 && b->kind != 4 &&
                b->kind != 5 && b->kind != 6 && b->kind != 8 &&
                b->kind != 9 && ah > 0.001f) {
                angle = -atan2f(b->vy, b->vx);
            }
            gfx_quad(bown->tex[tex].tex, floorf(sx_of(b->x + dox)),
                     floorf(sy_of(b->y + doy)),
                     floorf(aw * PPU * bscale) * (bmirror ? -1.0f : 1.0f),
                     floorf(ah * PPU * bscale),
                     angle, 0, 0, 1, 1, 255, 255, 255, 255);
        } else if (b->friendly) {
            gfx_rect(sx_of(b->x) - 5, sy_of(b->y) - 5, 10, 10,
                     255, 230, 120, 255);
        } else {
            gfx_rect(sx_of(b->x) - 6, sy_of(b->y) - 6, 12, 12,
                     255, 90, 200, 255);
        }
    }
    for (int orb_slot = 0; orb_slot < 4; orb_slot++) {
        if (G.orb_hit_t[orb_slot] <= 0.0f) continue;
        /* Exact Enemy紫爆発 graph from PIDs 260-265, all under the root's
         * 0.30 local scale.  Smoke and SmokeArcs are alpha-blended; the
         * burst, flicks and BigGlow are additive. */
        const float T = 1.30f;
        float age = T - G.orb_hit_t[orb_slot];
        float hx = G.orb_hit_x[orb_slot], hy = G.orb_hit_y[orb_slot];
        unsigned int base = 0x51ed270bu;
        /* Impact Smoke/SmokeArcs/SmokeTrail (PSR 277/278/279) use
         * atlas_big_modular_AB row 3, the same white modular sheet as the
         * projectile's smoke child.  fire_pixel_purple is only the Flicks
         * (PSR 286) material. */
        GLuint smoke_tex = G.ui_effect_modular.tex ?
                           G.ui_effect_modular.tex : G.ui_effect_smoke.tex;
        float smoke_v0 = G.ui_effect_modular.tex ? 3.0f / 8.0f : 0.0f;
        float smoke_v1 = G.ui_effect_modular.tex ? 4.0f / 8.0f : 1.0f;

        /* Smoke (261): 30, life .7-1.2, speed 3-9, size 1.8-2.8, no
         * gravity, atlas row 3, dark purple -> gray with its authored
         * alpha ramp. */
        static const float s_ct[2] = {0.0f, 0.579889f};
        static const float s_rgb[6] = {0.427451f, 0.196078f, 0.552941f,
                                       0.239216f, 0.192157f, 0.337255f};
        static const float s_at[4] = {0.0f, 0.208056f, 0.7338f, 1.0f};
        static const float s_av[4] = {0.219608f, 1.0f, 1.0f, 0.0f};
        if (smoke_tex) {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            for (int k = 0; k < 30; k++) {
                unsigned int key = base + (unsigned int)k * 0x9e3779b9u + 0x1000u;
                float life = 0.70f + 0.50f * orb_random(key + 1u);
                if (age >= life) continue;
                float dir = 2.0f * (float)M_PI * orb_random(key + 2u);
                float spd = (3.0f + 6.0f * orb_random(key + 3u)) * 0.30f;
                float rad = 0.80f * 0.30f;
                float u = age / life;
                float sz = (1.8f + 1.0f * orb_random(key + 4u)) * 0.30f *
                           (0.5041f + 0.4959f * u);
                sz *= PPU;
                /* frameOverTime: single 0->1 curve, end slope 2, scalar
                 * .8888889 (serialized 261). */
                int frame = e7_frame_curve(u, 0.0f, 2.0f, 0.8888889f);
                unsigned char r, g, bb;
                e7_rgb_at(s_ct, s_rgb, 2, u, &r, &g, &bb);
                unsigned char a = (unsigned char)(255.0f *
                                   e7_alpha_at(s_at, s_av, 4, u));
                gfx_quad(smoke_tex,
                         sx_of(hx + cosf(dir) * (rad + spd * age)),
                         sy_of(hy + sinf(dir) * (rad + spd * age)),
                         sz, sz, 0, frame / 8.0f, smoke_v0,
                         (frame + 1) / 8.0f, smoke_v1, r, g, bb, a);
            }
        }

        /* SmokeArcs (264): 7, life .45-.9, speed 35-55, gravity 3,
         * size 1.8-2.8 shrinking to 0, gray with alpha held to .199. */
        if (smoke_tex) {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            for (int k = 0; k < 7; k++) {
                unsigned int key = base + (unsigned int)k * 0x85ebca6bu + 0x2000u;
                float life = 0.45f + 0.45f * orb_random(key + 1u);
                if (age >= life) continue;
                float dir = 2.0f * (float)M_PI * orb_random(key + 2u);
                float spd = (35.0f + 20.0f * orb_random(key + 3u)) * 0.30f;
                float u = age / life;
                float sz = (1.8f + 1.0f * orb_random(key + 4u)) * 0.30f *
                           (1.0f - u) * PPU;
                float fall = 0.5f * 9.81f * 3.0f * age * age;
                /* Serialized 264: same single-curve scalar as 261. */
                int frame = e7_frame_curve(u, 0.0f, 2.0f, 0.8888889f);
                float a = age < 0.1991f * life
                              ? 1.0f : (1.0f - u) / 0.8009f;
                gfx_quad(smoke_tex,
                         sx_of(hx + cosf(dir) * spd * age),
                         sy_of(hy + sinf(dir) * spd * age - fall),
                         sz, sz, 0, frame / 8.0f, smoke_v0,
                         (frame + 1) / 8.0f, smoke_v1,
                         56, 57, 64, (unsigned char)(a * 255.0f));
            }
        }

        /* SmokeTrail (262): the SmokeArcs birth sub-emitter.  Seven
         * stationary puffs, life .6-.7, size 1.8-2.8, gravity .2. */
        if (smoke_tex) {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            for (int k = 0; k < 7; k++) {
                unsigned int key = base + (unsigned int)k * 0xc2b2ae35u + 0x2500u;
                float life = 0.60f + 0.10f * orb_random(key + 1u);
                if (age >= life) continue;
                float dir = 2.0f * (float)M_PI * orb_random(key + 2u);
                float rad = 0.80f * 0.30f * orb_random(key + 3u);
                float u = age / life;
                float sz = (1.8f + 1.0f * orb_random(key + 4u)) * 0.30f *
                           (0.5041f + 0.4959f * u);
                float fall = 0.5f * 9.81f * 0.2f * age * age;
                /* Serialized 262: same single-curve scalar as 261. */
                int frame = e7_frame_curve(u, 0.0f, 2.0f, 0.8888889f);
                float a = age < 0.1767f * life
                              ? 1.0f : (1.0f - u) / 0.8233f;
                /* ColorModule (PID 262): 0.4667/0.2549/0.5608 at t=0 ->
                 * 0.2353/0.2196/0.2510 at t=0.504433. */
                float tr = 119.0f + (60.0f - 119.0f) * (u / 0.504433f);
                float tg = 65.0f + (56.0f - 65.0f) * (u / 0.504433f);
                float tb = 143.0f + (64.0f - 143.0f) * (u / 0.504433f);
                if (u >= 0.504433f) { tr = 60.0f; tg = 56.0f; tb = 64.0f; }
                gfx_quad(smoke_tex,
                         sx_of(hx + cosf(dir) * rad),
                         sy_of(hy + sinf(dir) * rad - fall),
                         sz, sz, 0, frame / 8.0f, smoke_v0,
                         (frame + 1) / 8.0f, smoke_v1,
                         (unsigned char)tr, (unsigned char)tg,
                         (unsigned char)tb, (unsigned char)(a * 255.0f));
            }
        }

        /* Purple burst (260): 9, life .2-.4, speed 7-12, size 2.1-2.6
         * clamped to the .5 renderer limit, gravity .2, UV .2757 -> 1,
         * white -> magenta with the late alpha cut. */
        static const float b_ct[2] = {0.0f, 1.0f};
        static const float b_rgb[6] = {1.0f, 1.0f, 1.0f,
                                       1.0f, 0.0f, 1.0f};
        static const float b_at[3] = {0.0f, 0.935225f, 1.0f};
        static const float b_av[3] = {1.0f, 1.0f, 0.0f};
        if (G.ui_effect_intro.tex) {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            for (int k = 0; k < 9; k++) {
                unsigned int key = base + (unsigned int)k * 0x9e3779b9u + 0x3000u;
                float life = 0.20f + 0.20f * orb_random(key + 1u);
                if (age >= life) continue;
                float dir = 2.0f * (float)M_PI * orb_random(key + 2u);
                float spd = (7.0f + 5.0f * orb_random(key + 3u)) * 0.30f;
                float rad = 0.15f * 0.30f;
                float u = age / life;
                float sz = (2.1f + 0.5f * orb_random(key + 4u)) * 0.30f * PPU;
                sz = cap_particle_px(sz, 0.5f);
                float fall = 0.5f * 9.81f * 0.2f * age * age;
                /* frameOverTime is a random value between the 0->1 and
                 * .2757->1 curves, so each particle starts somewhere in
                 * 0...2757 and converges to the last cell. */
                float ft0 = 0.2757f * orb_random(key + 7u);
                float ft = ft0 + (1.0f - ft0) * u;
                int frame = (int)(ft * 64.0f);
                if (frame < 0) frame = 0;
                if (frame > 63) frame = 63;
                int col = frame % 8, row = frame / 8;
                unsigned char r, g, bb;
                e7_rgb_at(b_ct, b_rgb, 2, u, &r, &g, &bb);
                unsigned char a = (unsigned char)(255.0f *
                                   e7_alpha_at(b_at, b_av, 3, u));
                float rot = 2.0f * (float)M_PI * orb_random(key + 6u);
                gfx_quad(G.ui_effect_intro.tex,
                         sx_of(hx + cosf(dir) * (rad + spd * age)),
                         sy_of(hy + sinf(dir) * (rad + spd * age) - fall),
                         sz, sz, rot, col / 8.0f, row / 8.0f,
                         (col + 1) / 8.0f, (row + 1) / 8.0f,
                         r, g, bb, a);
            }
        }

        /* Flicks (263): 30-35, life .4-.7, speed 5.6-7, size 1-1.2,
         * gravity 3, 3x3 sheet with a static random cell 8-9 and size
         * 1 -> .044 after .487. */
        static const float f_ct[3] = {0.0f, 0.570459f, 0.997710f};
        static const float f_rgb[9] = {1.0f, 1.0f, 1.0f,
                                       1.0f, 0.0f, 1.0f,
                                       0.447059f, 0.0f, 1.0f};
        if (G.ui_effect_prelight.tex) {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            int flick_count = 30 + (int)(orb_random(base + 0x4f00u) * 6.0f);
            for (int k = 0; k < flick_count; k++) {
                unsigned int key = base + (unsigned int)k * 0x85ebca6bu + 0x4000u;
                float life = 0.40f + 0.30f * orb_random(key + 1u);
                if (age >= life) continue;
                float dir = 2.0f * (float)M_PI * orb_random(key + 2u);
                float spd = (5.6f + 1.4f * orb_random(key + 3u)) * 0.30f;
                float rad = 0.60f * 0.30f;
                float u = age / life;
                float sc = u < 0.487f ? 1.0f
                          : 1.0f - 0.956f * (u - 0.487f) / 0.513f;
                float sz = (1.0f + 0.2f * orb_random(key + 4u)) * 0.30f *
                           sc * PPU;
                float fall = 0.5f * 9.81f * 3.0f * age * age;
                /* frameOverTime is random-between-constants 8..9; both
                 * clamp to the last 3x3 cell (row 2, col 2). */
                int cell = 8;
                int col = cell % 3, row = cell / 3;
                float rot = 2.0f * (float)M_PI * orb_random(key + 6u);
                unsigned char r, g, bb;
                e7_rgb_at(f_ct, f_rgb, 3, u, &r, &g, &bb);
                gfx_quad(G.ui_effect_prelight.tex,
                         sx_of(hx + cosf(dir) * (rad + spd * age)),
                         sy_of(hy + sinf(dir) * (rad + spd * age) - fall),
                         sz, sz, rot, col / 3.0f, row / 3.0f,
                         (col + 1) / 3.0f, (row + 1) / 3.0f,
                         r, g, bb, 255);
            }
        }

        /* BigGlow (265): one purple particle, .30 s, start size 9 * .3
         * clamped to the renderer's 0.5 viewport limit, shrink to .314.
         * startColor is (93,0,255,.678), so alpha 1 -> 0 runs at .678. */
        if (age < 0.30f && G.ui_effect_glow.tex) {
            float u = age / 0.30f;
            float sz = 9.0f * 0.30f * (1.0f - 0.686f * u) * PPU;
            sz = cap_particle_px(sz, 0.5f);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            gfx_quad(G.ui_effect_glow.tex, sx_of(hx), sy_of(hy), sz, sz, 0,
                     0, 0, 1, 1, 93, 0, 255,
                     (unsigned char)((1.0f - u) * 0.678431f * 255.0f));
        }
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
}

/* SizeModule curve: .24345 at 0, 1 at .20057, 1 at .48424, .21260 at 1. */
static float effect_size_curve(float t)
{
    if (t < 0.200573f) return 0.243454f + (1.0f - 0.243454f) * (t / 0.200573f);
    if (t < 0.484241f) return 1.0f;
    return 1.0f + (0.212599f - 1.0f) * ((t - 0.484241f) / 0.515759f);
}

static float gradient_alpha(const float *times, const float *vals, int n,
                            float t)
{
    if (t <= times[0]) return vals[0];
    if (t >= times[n - 1]) return vals[n - 1];
    for (int i = 1; i < n; i++) {
        if (t <= times[i]) {
            float k = (t - times[i - 1]) / (times[i] - times[i - 1]);
            return vals[i - 1] + (vals[i] - vals[i - 1]) * k;
        }
    }
    return vals[n - 1];
}

static void gradient_rgb(const float *times, const float *rgb, int n, float t,
                         float *r, float *g, float *b)
{
    if (t <= times[0]) {
        *r = rgb[0]; *g = rgb[1]; *b = rgb[2];
        return;
    }
    int i = 0;
    if (t >= times[n - 1]) i = n - 1;
    else {
        for (i = 1; i < n; i++)
            if (t <= times[i]) break;
    }
    int j = i + 1 < n ? i + 1 : i;
    float k = 0.0f;
    if (i != j && times[j] != times[i])
        k = (t - times[i]) / (times[j] - times[i]);
    *r = rgb[i * 3] + (rgb[j * 3] - rgb[i * 3]) * k;
    *g = rgb[i * 3 + 1] + (rgb[j * 3 + 1] - rgb[i * 3 + 1]) * k;
    *b = rgb[i * 3 + 2] + (rgb[j * 3 + 2] - rgb[i * 3 + 2]) * k;
}

/* EnemyBreak/SizeModule: 0.2434544 at birth, 1 at .2005731, held to
 * .4842407, then 0.2125986 at the end.  Every key has zero tangents, so
 * Unity's cubic Hermite reduces to smoothstep on each moving segment. */
static float break_smoothstep(float t, float t0, float t1,
                              float v0, float v1)
{
    float u = (t - t0) / (t1 - t0);
    return v0 + (v1 - v0) * (u * u * (3.0f - 2.0f * u));
}

static float effect_break_scale(float t)
{
    if (t <= 0.2005731f)
        return break_smoothstep(t, 0.0f, 0.2005731f, 0.2434544f, 1.0f);
    if (t <= 0.4842407f) return 1.0f;
    return break_smoothstep(t, 0.4842407f, 1.0f, 1.0f, 0.2125986f);
}

static void effect_color(const EffectParticle *p, float t,
                         unsigned char *r, unsigned char *g, unsigned char *b,
                         unsigned char *a)
{
    float fr = 1.0f, fg = 1.0f, fb = 1.0f;
    float alpha = 1.0f;
    if (p->kind == EFFECT_PRELIGHT) {
        /* Serialized 死ぬ前光 gradient: white -> magenta -> purple. */
        if (t <= 0.199f) {
            fr = 1.0f; fg = 1.0f; fb = 1.0f;
        } else if (t < 0.622f) {
            float k = (t - 0.199f) / 0.423f;
            fr = 1.0f; fg = 1.0f - k; fb = 1.0f - 0.027f * k;
        } else {
            float k = (t - 0.622f) / 0.376f;
            fr = 1.0f - 0.592f * k; fg = 0.0f; fb = 0.973f + 0.027f * k;
        }
    } else if (p->kind == EFFECT_INTRO || p->kind == EFFECT_LONG_ROOT) {
        /* Effect紫爆発 / Effect紫長い爆発 root: white -> magenta, with the
         * final alpha key at .935. */
        fr = 1.0f; fg = 1.0f - t; fb = 1.0f;
        if (t > 0.935f) alpha = (1.0f - t) / 0.065f;
    } else if (p->kind == EFFECT_INTRO_GLOW ||
               p->kind == EFFECT_LONG_GLOW) {
        /* Both purple bursts' BigGlow: startColor (93,0,255,.678). */
        fr = 93.0f / 255.0f; fg = 0.0f; fb = 1.0f;
        alpha = 0.678431f * (1.0f - t);
    } else if (p->kind == EFFECT_INTRO_ARCS ||
               p->kind == EFFECT_LONG_ARCS ||
               p->kind == EFFECT_BOSS_DEATH_ARCS) {
        /* SmokeArcs: gray, alpha held through .1991 then linear to zero. */
        fr = 56.0f / 255.0f; fg = 57.0f / 255.0f; fb = 64.0f / 255.0f;
        alpha = (t < 0.1991f) ? 1.0f : (1.0f - t) / 0.8009f;
    } else if (p->kind == EFFECT_INTRO_TRAIL) {
        /* SmokeTrail: purple-gray to gray by .5044, alpha fade after .1767. */
        float k = t < 0.504433f ? t / 0.504433f : 1.0f;
        fr = (119.0f + (60.0f - 119.0f) * k) / 255.0f;
        fg = (65.0f + (56.0f - 65.0f) * k) / 255.0f;
        fb = (143.0f + (64.0f - 143.0f) * k) / 255.0f;
        alpha = (t < 0.1767f) ? 1.0f : (1.0f - t) / 0.8233f;
    } else if (p->kind == EFFECT_INTRO_SMOKE ||
               p->kind == EFFECT_LONG_SMOKE) {
        /* Smoke: dark purple -> gray, with the authored alpha ramp. */
        static const float sct[2] = {0.0f, 0.579889f};
        static const float srgb[6] = {0.427451f, 0.196078f, 0.552941f,
                                      0.239216f, 0.192157f, 0.337255f};
        static const float sat[4] = {0.0f, 0.208056f, 0.7338f, 1.0f};
        static const float sav[4] = {0.219608f, 1.0f, 1.0f, 0.0f};
        gradient_rgb(sct, srgb, 2, t, &fr, &fg, &fb);
        alpha = gradient_alpha(sat, sav, 4, t);
    } else if (p->kind == EFFECT_INTRO_FLICKS ||
               p->kind == EFFECT_LONG_FLICKS) {
        /* Flicks: white -> magenta -> purple, alpha 1. */
        if (t < 0.570459f) {
            float k = t / 0.570459f;
            fr = 1.0f; fg = 1.0f - k; fb = 1.0f;
        } else {
            float k = (t - 0.570459f) / (1.0f - 0.570459f);
            fr = 1.0f - 0.552941f * k; fg = 0.0f; fb = 1.0f;
        }
        alpha = 1.0f;
    } else if (p->kind == EFFECT_BIG ||
               p->kind == EFFECT_BOSS_DEATH_GLOW) {
        /* DeathStandard root glow: alpha 0 -> 1 at .016, then 1 -> 0. */
        alpha = (t < 0.016f) ? (t / 0.016f) : (1.0f - t);
    } else if (p->kind == EFFECT_RING || p->kind == EFFECT_PRELIGHT_RING) {
        /* Ring: alpha stays 1 through .481, then fades out by 1. */
        alpha = (t < 0.481f) ? 1.0f : (1.0f - t) / 0.519f;
    } else if (p->kind == EFFECT_HGLOW ||
               p->kind == EFFECT_PRELIGHT_HGLOW) {
        /* HorizontalGlow startColor alpha .7294118, then ColorModule
         * 1 -> 0 over its .45 s lifetime. */
        alpha = 0.72941178f * (1.0f - t);
    } else if (p->kind == EFFECT_BIG_SPARKS ||
               p->kind == EFFECT_BOSS_DEATH_SPARKS) {
        /* DeathStandard/Sparks ColorModule: white until .99704, then only
         * the red channel falls to .61176.  Alpha stays 1 for the lifetime. */
        if (t < 0.9970398f) {
            fr = 1.0f; fg = 1.0f; fb = 1.0f;
        } else {
            float k = (t - 0.9970398f) / (1.0f - 0.9970398f);
            fr = 1.0f - 0.38824f * k;
            fg = 1.0f;
            fb = 1.0f;
        }
        alpha = 1.0f;
    } else if (p->kind == EFFECT_SMOKE_RADIAL ||
               p->kind == EFFECT_SMOKE_CENTRAL ||
               p->kind == EFFECT_BOSS_DEATH_RADIAL ||
               p->kind == EFFECT_BOSS_DEATH_CENTRAL) {
        /* atlas_big row 3: white -> #383940, with alpha 0->1 at .2080568,
         * held through .6174563, then faded to 0.  Its material is
         * alpha-blended, not additive. */
        fr = 1.0f - (1.0f - 0.21960784f) * t;
        fg = 1.0f - (1.0f - 0.22352941f) * t;
        fb = 1.0f - (1.0f - 0.25098040f) * t;
        if (t < 0.2080568f) alpha = t / 0.2080568f;
        else if (t <= 0.6174563f) alpha = 1.0f;
        else alpha = (1.0f - t) / (1.0f - 0.6174563f);
    } else if (p->kind == EFFECT_BOSS_DEATH_TRAIL) {
        /* 死ぬ大爆発/SmokeTrail: magenta -> gray, alpha 0->1 at .2080568,
         * held through .6174563, then faded to 0. */
        fr = 1.0f - (1.0f - 0.21960784f) * t;
        fg = 0.0f + 0.22352941f * t;
        fb = 0.7647059f + (0.25098040f - 0.7647059f) * t;
        if (t < 0.2080568f) alpha = t / 0.2080568f;
        else if (t <= 0.6174563f) alpha = 1.0f;
        else alpha = (1.0f - t) / (1.0f - 0.6174563f);
    } else if (p->kind == EFFECT_MINIFIRE) {
        /* MiniFire: white -> yellow at .89 -> transparent red at 1. */
        if (t < 0.89f) {
            float k = t / 0.89f;
            fr = 1.0f; fg = 1.0f; fb = 1.0f - k;
            alpha = 1.0f;
        } else {
            float k = (t - 0.89f) / 0.11f;
            fr = 1.0f; fg = 1.0f - k; fb = 0.0f;
            alpha = 1.0f - k;
        }
    } else if (p->kind == EFFECT_RECOVERY) {
        /* RecoveryEffect ColorModule: 2 color keys (white -> green) and a
         * 7-key alpha flash.  The alpha keys are the authored gradient; the
         * texture supplies the green particles. */
        static const float ct[2] = {37386.0f / 65535.0f, 1.0f};
        static const float crgb[6] = {1.0f, 1.0f, 1.0f,
                                      0.0f, 1.0f, 0.007843138f};
        static const float at[7] = {0.0f, 16567.0f / 65535.0f,
                                    17447.0f / 65535.0f,
                                    37386.0f / 65535.0f,
                                    38412.0f / 65535.0f,
                                    52193.0f / 65535.0f, 1.0f};
        static const float av[7] = {1.0f, 0.0f, 0.9921569f, 0.0f,
                                    0.9921569f, 0.9921569f, 0.0f};
        gradient_rgb(ct, crgb, 2, t, &fr, &fg, &fb);
        alpha = gradient_alpha(at, av, 7, t);
    } else if (p->kind == EFFECT_RECOVERY_GLOW) {
        /* RecoveryEffect/BigGlow: startColor green with alpha .7176471;
         * ColorModule is white -> white, alpha 1 -> 0. */
        static const float at[2] = {1026.0f / 65535.0f, 1.0f};
        static const float av[2] = {1.0f, 0.0f};
        fr = 0.0f; fg = 1.0f; fb = 0.0f;
        alpha = 0.7176471f * gradient_alpha(at, av, 2, t);
    } else if (p->kind == EFFECT_RECOVERY_STAR) {
        /* BigStar ColorModule: white -> (0.678,1,0) -> green; alpha is 1. */
        static const float ct[3] = {12169.0f / 65535.0f,
                                    33867.0f / 65535.0f,
                                    64216.0f / 65535.0f};
        static const float crgb[9] = {1.0f, 1.0f, 1.0f,
                                      0.6784314f, 1.0f, 0.0f,
                                      0.0f, 1.0f, 0.0f};
        gradient_rgb(ct, crgb, 3, t, &fr, &fg, &fb);
        alpha = 1.0f;
    } else if (p->kind == EFFECT_RECOVERY_FLICK) {
        /* Flicks ColorModule: white -> (0.690,1,0) -> (0.0745,1,0),
         * with the authored 3-key alpha fade after .8905. */
        static const float ct[3] = {31815.0f / 65535.0f,
                                    47355.0f / 65535.0f,
                                    64216.0f / 65535.0f};
        static const float crgb[9] = {1.0f, 1.0f, 1.0f,
                                      0.6901961f, 1.0f, 0.0f,
                                      0.07450981f, 1.0f, 0.0f};
        static const float at[3] = {0.0f, 58351.0f / 65535.0f,
                                    58644.0f / 65535.0f};
        static const float av[3] = {1.0f, 1.0f, 0.0f};
        gradient_rgb(ct, crgb, 3, t, &fr, &fg, &fb);
        alpha = gradient_alpha(at, av, 3, t);
    } else if (p->kind == EFFECT_SAVE) {
        /* SavePoint root ColorModule: white -> sheet blue, with the same
         * 7-key alpha flash as RecoveryEffect. */
        static const float ct[2] = {37386.0f / 65535.0f, 1.0f};
        static const float crgb[6] = {1.0f, 1.0f, 1.0f,
                                      0.0f, 0.007843138f, 1.0f};
        static const float at[7] = {0.0f, 16567.0f / 65535.0f,
                                    17447.0f / 65535.0f,
                                    37386.0f / 65535.0f,
                                    38412.0f / 65535.0f,
                                    52193.0f / 65535.0f, 1.0f};
        static const float av[7] = {1.0f, 0.0f, 0.9921569f, 0.0f,
                                    0.9921569f, 0.9921569f, 0.0f};
        gradient_rgb(ct, crgb, 2, t, &fr, &fg, &fb);
        alpha = gradient_alpha(at, av, 7, t);
    } else if (p->kind == EFFECT_SAVE_STAR) {
        /* SavePoint/BigStar ColorModule: white -> cyan -> blue-violet.
         * The alpha keys hold at 1; the size curve supplies the fade. */
        static const float ct[3] = {12169.0f / 65535.0f,
                                    33867.0f / 65535.0f,
                                    64216.0f / 65535.0f};
        static const float crgb[9] = {1.0f, 1.0f, 1.0f,
                                      0.0f, 1.0f, 1.0f,
                                      0.07450981f, 0.0f, 1.0f};
        gradient_rgb(ct, crgb, 3, t, &fr, &fg, &fb);
        alpha = 1.0f;
    } else if (p->kind == EFFECT_SAVE_GLOW) {
        /* SavePoint/BigGlow: POST-COLOR blue startColor with alpha .3921569;
         * ColorModule is white -> white with alpha 0 -> 1 at .5015 -> 0. */
        static const float at[3] = {0.0f, 0.5015f, 1.0f};
        static const float av[3] = {0.0f, 1.0f, 0.0f};
        fr = 0.0f; fg = 0.007843138f; fb = 1.0f;
        alpha = 0.3921569f * gradient_alpha(at, av, 3, t);
    }
    /* EnemyBreak's active color keys are all white and its alpha is 1;
     * the fire particles simply die at the end of their lifetime. */
    *r = (unsigned char)(fr * 255.0f);
    *g = (unsigned char)(fg * 255.0f);
    *b = (unsigned char)(fb * 255.0f);
    *a = (unsigned char)(alpha * 255.0f);
}

/* The save burst is not on the Effect layer.  SavePoint root, BigStar and
 * BigGlow all serialize on Ground_Top 4, order 10, above the authored
 * foreground quads (orders 0-7).  Draw that group first, then Effect 5. */
static void draw_effects_pass(int save_layer)
{
    if (!G.ui_effect_ok && !G.ui_shot_fire_ok && !G.ui_recovery_fx_ok &&
        !G.ui_save_effect_ok)
        return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);   /* fire_pixel_modular_ADD */
    int normal_blend = 0;
    for (int i = 0; i < MAX_EFFECT_PARTICLES; i++) {
        const EffectParticle *p = &G.effect_particles[i];
        if (!p->active) continue;
        int is_save = (p->kind == EFFECT_SAVE ||
                       p->kind == EFFECT_SAVE_STAR ||
                       p->kind == EFFECT_SAVE_GLOW);
        if (save_layer != is_save) continue;
        if (p->kind <= EFFECT_SMOKE_CENTRAL && !G.ui_effect_ok) continue;
        if (p->kind >= EFFECT_INTRO_ARCS &&
            p->kind <= EFFECT_BOSS_DEATH_TRAIL && !G.ui_effect_ok) continue;
        if (p->kind == EFFECT_MINIFIRE && !G.ui_shot_fire_ok) continue;
        if ((p->kind == EFFECT_RECOVERY || p->kind == EFFECT_RECOVERY_GLOW ||
             p->kind == EFFECT_RECOVERY_STAR ||
             p->kind == EFFECT_RECOVERY_FLICK) &&
            !G.ui_recovery_fx_ok) continue;
        if ((p->kind == EFFECT_SAVE || p->kind == EFFECT_SAVE_STAR) &&
            !G.ui_save_effect_ok) continue;
        if (p->kind == EFFECT_SAVE_GLOW && !G.ui_enemy7_orb.tex) continue;
        if (p->kind == EFFECT_RECOVERY_GLOW && !G.ui_enemy7_orb.tex) continue;
        float local_t = p->t - p->delay;
        if (local_t < 0.0f) continue;
        float t = local_t / p->life;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        GLuint tex = G.ui_effect_break.tex;
        float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
        if (p->kind == EFFECT_MINIFIRE) {
            /* fire_pixel_red is a 3x3 flipbook at 30 fps. */
            tex = G.ui_shot_fire.tex;
            int frame = (int)(t * 9.0f);
            if (frame < 0) frame = 0;
            if (frame > 8) frame = 8;
            int col = frame % 3, row = frame / 3;
            u0 = col / 3.0f; v0 = row / 3.0f;
            u1 = (col + 1) / 3.0f; v1 = (row + 1) / 3.0f;
        } else if (p->kind == EFFECT_RECOVERY) {
            tex = G.ui_recovery_fx.tex;
            /* RecoveryEffect root: Single Row 2 with a constant .875
             * frameOverTime, i.e. the last cell of that row.  Using cell 0
             * left the pickup burst looking like a thin sparkle instead of
             * the authored fully-expanded ring. */
            u0 = 7.0f / 8.0f;
            v0 = 2.0f / 8.0f;
            u1 = 1.0f;
            v1 = 3.0f / 8.0f;
        } else if (p->kind == EFFECT_RECOVERY_STAR ||
                   p->kind == EFFECT_RECOVERY_FLICK) {
            tex = G.ui_recovery_fx.tex;
            /* BigStar/Flicks both animate the green 8x8 row 2.  Flicks'
             * UV module has cycles=3, so it runs the row three times. */
            float ft = p->kind == EFFECT_RECOVERY_FLICK ? t * 3.0f : t;
            ft -= floorf(ft);
            int frame = (int)(ft * 8.0f);
            if (frame < 0) frame = 0;
            if (frame > 7) frame = 7;
            u0 = frame / 8.0f;
            v0 = 2.0f / 8.0f;
            u1 = (frame + 1) / 8.0f;
            v1 = 3.0f / 8.0f;
        } else if (p->kind == EFFECT_RECOVERY_GLOW) {
            /* RecoveryEffect/BigGlow material is atlas_big_purple with its
             * UV module disabled, so the PC samples the whole 8x8 atlas. */
            tex = G.ui_enemy7_orb.tex;
        } else if (p->kind == EFFECT_SAVE) {
            /* SavePoint root: single row 2, constant frame .875 -> the last
             * cell of the blue 8x8 atlas. */
            tex = G.ui_save_effect.tex;
            u0 = 7.0f / 8.0f; v0 = 2.0f / 8.0f;
            u1 = 1.0f; v1 = 3.0f / 8.0f;
        } else if (p->kind == EFFECT_SAVE_STAR) {
            /* SavePoint/BigStar: row 2, cycles 2, frameOverTime 0 -> 1. */
            tex = G.ui_save_effect.tex;
            float ft = t * 2.0f;
            ft -= floorf(ft);
            int frame = (int)(ft * 8.0f);
            if (frame < 0) frame = 0;
            if (frame > 7) frame = 7;
            u0 = frame / 8.0f; v0 = 2.0f / 8.0f;
            u1 = (frame + 1) / 8.0f; v1 = 3.0f / 8.0f;
        } else if (p->kind == EFFECT_SAVE_GLOW) {
            /* SavePoint/BigGlow also uses atlas_big_purple. */
            tex = G.ui_enemy7_orb.tex;
        } else if (p->kind == EFFECT_BIG ||
                   p->kind == EFFECT_BOSS_DEATH_GLOW) {
            tex = G.ui_effect_glow.tex;
        } else if (p->kind == EFFECT_RING ||
                   p->kind == EFFECT_PRELIGHT_RING) {
            tex = G.ui_effect_ring.tex;
            /* Ring's authored UV module: 4x4, Whole Sheet, frameOverTime
             * .8742857 -> .1542857 over the .30 s lifetime. */
            float ft = 0.8742857f + (0.1542857f - 0.8742857f) * t;
            int frame = (int)(ft * 16.0f);
            if (frame < 0) frame = 0;
            if (frame > 15) frame = 15;
            int col = frame % 4, row = frame / 4;
            u0 = col / 4.0f; v0 = row / 4.0f;
            u1 = (col + 1) / 4.0f; v1 = (row + 1) / 4.0f;
        } else if (p->kind == EFFECT_HGLOW ||
                   p->kind == EFFECT_PRELIGHT_HGLOW ||
                   p->kind == EFFECT_INTRO_GLOW ||
                   p->kind == EFFECT_LONG_GLOW) {
            tex = G.ui_effect_glow.tex;
        } else if (p->kind == EFFECT_INTRO_ARCS ||
                   p->kind == EFFECT_INTRO_TRAIL ||
                   p->kind == EFFECT_INTRO_SMOKE ||
                   p->kind == EFFECT_LONG_ARCS ||
                   p->kind == EFFECT_LONG_SMOKE ||
                   p->kind == EFFECT_BOSS_DEATH_ARCS) {
            /* Effect紫爆発 / Effect紫長い爆発 / 死ぬ大爆発 smoke children
             * use atlas_big_modular_AB row 3. */
            int modular = G.ui_effect_modular.tex != 0;
            tex = modular ? G.ui_effect_modular.tex : G.ui_effect_smoke.tex;
            v0 = modular ? 3.0f / 8.0f : 0.0f;
            v1 = modular ? 4.0f / 8.0f : 1.0f;
            int frame = e7_frame_curve(t, 0.0f, 2.0f, 0.8888889f);
            u0 = frame / 8.0f;
            u1 = (frame + 1) / 8.0f;
        } else if (p->kind == EFFECT_BOSS_DEATH_TRAIL) {
            /* SmokeTrail uses atlas_big_modular row 3 with a 0 -> 1
             * frameOverTime over its own lifetime. */
            int modular = G.ui_effect_modular.tex != 0;
            tex = modular ? G.ui_effect_modular.tex : G.ui_effect_smoke.tex;
            v0 = modular ? 3.0f / 8.0f : 0.0f;
            v1 = modular ? 4.0f / 8.0f : 1.0f;
            int frame = (int)(t * 8.0f);
            if (frame < 0) frame = 0;
            if (frame > 7) frame = 7;
            u0 = frame / 8.0f;
            u1 = (frame + 1) / 8.0f;
        } else if (p->kind == EFFECT_SMOKE_RADIAL ||
                   p->kind == EFFECT_SMOKE_CENTRAL ||
                   p->kind == EFFECT_BOSS_DEATH_RADIAL ||
                   p->kind == EFFECT_BOSS_DEATH_CENTRAL) {
            tex = G.ui_effect_smoke.tex;
            /* Both smoke prefabs use Single Row, row 3, frameOverTime
             * 0 -> 1 after .034965 s.  The data file stores that row as an
             * 8-frame horizontal strip, so only U changes. */
            float ft = (t <= 0.034965f) ? 0.0f :
                       (t - 0.034965f) / (1.0f - 0.034965f);
            int col = (int)(ft * 8.0f);
            if (col < 0) col = 0;
            if (col > 7) col = 7;
            u0 = col / 8.0f;
            u1 = (col + 1) / 8.0f;
        } else if (p->kind == EFFECT_BIG_SPARKS ||
                   p->kind == EFFECT_BOSS_DEATH_SPARKS) {
            /* fire_pixel cell 8 (third row, third column). */
            tex = G.ui_effect_break.tex;
            u0 = 2.0f / 3.0f; v0 = 2.0f / 3.0f;
            u1 = 1.0f; v1 = 1.0f;
        } else if (p->kind == EFFECT_INTRO ||
                   p->kind == EFFECT_LONG_ROOT) {
            tex = G.ui_effect_intro.tex;
            /* frameOverTime .2757 -> 1 over lifetime on an 8x8 sheet. */
            int frame = (int)((0.2757f + (1.0f - 0.2757f) * t) * 64.0f);
            if (frame < 0) frame = 0;
            if (frame > 63) frame = 63;
            int col = frame % 8, row = frame / 8;
            u0 = col / 8.0f; v0 = row / 8.0f;
            u1 = (col + 1) / 8.0f; v1 = (row + 1) / 8.0f;
        } else if (p->kind == EFFECT_PRELIGHT ||
                   p->kind == EFFECT_INTRO_FLICKS ||
                   p->kind == EFFECT_LONG_FLICKS) {
            /* Constant frameOverTime 4/9 on the 3x3 fire sheets: cell 4. */
            tex = G.ui_effect_prelight.tex;
            u0 = 1.0f / 3.0f; v0 = 1.0f / 3.0f;
            u1 = 2.0f / 3.0f; v1 = 2.0f / 3.0f;
        } else if (p->kind == EFFECT_BREAK) {
            /* EnemyBreak/fire_pixel: constant frame 4 on the 3x3 sheet. */
            tex = G.ui_effect_break.tex;
            u0 = 1.0f / 3.0f; v0 = 1.0f / 3.0f;
            u1 = 2.0f / 3.0f; v1 = 2.0f / 3.0f;
        }
        float sc;
        if (p->kind == EFFECT_INTRO || p->kind == EFFECT_LONG_ROOT)
            sc = 1.0f;
        else if (p->kind == EFFECT_BIG ||
                 p->kind == EFFECT_BOSS_DEATH_GLOW ||
                 p->kind == EFFECT_INTRO_GLOW ||
                 p->kind == EFFECT_LONG_GLOW)
            sc = 1.0f - 0.686f * t;
        else if (p->kind == EFFECT_BREAK)
            sc = effect_break_scale(t);
        else if (p->kind == EFFECT_RING ||
                 p->kind == EFFECT_PRELIGHT_RING)
            sc = 0.297f + 0.703f * t;
        else if (p->kind == EFFECT_HGLOW ||
                 p->kind == EFFECT_PRELIGHT_HGLOW)
            sc = 0.560f + 0.440f * t;
        else if (p->kind == EFFECT_BIG_SPARKS ||
                 p->kind == EFFECT_BOSS_DEATH_SPARKS)
            sc = (t < 0.76f) ? 1.0f : 1.0f - 0.956f * ((t - 0.76f) / 0.24f);
        else if (p->kind == EFFECT_SMOKE_RADIAL ||
                 p->kind == EFFECT_SMOKE_CENTRAL ||
                 p->kind == EFFECT_BOSS_DEATH_RADIAL ||
                 p->kind == EFFECT_BOSS_DEATH_CENTRAL ||
                 p->kind == EFFECT_INTRO_TRAIL ||
                 p->kind == EFFECT_INTRO_SMOKE ||
                 p->kind == EFFECT_LONG_SMOKE)
            sc = 0.504f + 0.496f * t;
        else if (p->kind == EFFECT_BOSS_DEATH_TRAIL)
            sc = (t < 0.1602f) ?
                 0.2406592f + 0.4395960f * (t / 0.1602f) :
                 0.6802552f + 0.3197448f * ((t - 0.1602f) / 0.8398f);
        else if (p->kind == EFFECT_INTRO_ARCS ||
                 p->kind == EFFECT_LONG_ARCS ||
                 p->kind == EFFECT_BOSS_DEATH_ARCS)
            sc = 1.0f - t;
        else if (p->kind == EFFECT_INTRO_FLICKS ||
                 p->kind == EFFECT_LONG_FLICKS)
            sc = (t < 0.487f) ? 1.0f :
                 1.0f - 0.956f * ((t - 0.487f) / 0.513f);
        else if (p->kind == EFFECT_RECOVERY)
            sc = t < 0.861244f ? 1.0f :
                 1.0f - 0.517544f * ((t - 0.861244f) / 0.138756f);
        else if (p->kind == EFFECT_RECOVERY_STAR)
            sc = t < 0.688406f ? 1.0f :
                 1.0f - (t - 0.688406f) / 0.311594f;
        else if (p->kind == EFFECT_RECOVERY_FLICK)
            sc = 1.0f - 0.491228f * t;
        else if (p->kind == EFFECT_RECOVERY_GLOW)
            sc = 1.0f - 0.685950f * t;
        else if (p->kind == EFFECT_SAVE)
            sc = t < 0.861244f ? 1.0f :
                 1.0f - 0.517544f * ((t - 0.861244f) / 0.138756f);
        else if (p->kind == EFFECT_SAVE_STAR)
            sc = t < 0.688406f ? 1.0f :
                 1.0f - (t - 0.688406f) / 0.311594f;
        else if (p->kind == EFFECT_SAVE_GLOW)
            sc = 1.0f - 0.685950f * t;
        else sc = effect_size_curve(t);
        float size = p->size * sc * PPU;
        /* These renderers serialize maxParticleSize 0.5 for the children and
         * 1.0 for the SavePoint root: fractions of the viewport, not world
         * units (0.5 = 270 px here). */
        if (p->kind == EFFECT_RECOVERY_STAR ||
            p->kind == EFFECT_RECOVERY_FLICK ||
            p->kind == EFFECT_RECOVERY_GLOW ||
            p->kind == EFFECT_SAVE_STAR ||
            p->kind == EFFECT_SAVE_GLOW ||
            (p->kind >= EFFECT_INTRO_ARCS &&
             p->kind <= EFFECT_BOSS_DEATH_TRAIL))
            size = cap_particle_px(size, 0.5f);
        if (p->kind == EFFECT_SAVE)
            size = cap_particle_px(size, 1.0f);
        unsigned char r, g, b, a;
        effect_color(p, t, &r, &g, &b, &a);
        int want_normal = (p->kind == EFFECT_SMOKE_RADIAL ||
                           p->kind == EFFECT_SMOKE_CENTRAL ||
                           p->kind == EFFECT_INTRO_ARCS ||
                           p->kind == EFFECT_INTRO_TRAIL ||
                           p->kind == EFFECT_INTRO_SMOKE ||
                           p->kind == EFFECT_LONG_ARCS ||
                           p->kind == EFFECT_LONG_SMOKE ||
                           p->kind == EFFECT_BOSS_DEATH_ARCS ||
                           p->kind == EFFECT_BOSS_DEATH_TRAIL ||
                           p->kind == EFFECT_BOSS_DEATH_RADIAL ||
                           p->kind == EFFECT_BOSS_DEATH_CENTRAL);
        if (want_normal != normal_blend) {
            glBlendFunc(GL_SRC_ALPHA, want_normal ? GL_ONE_MINUS_SRC_ALPHA : GL_ONE);
            normal_blend = want_normal;
        }
        gfx_quad(tex, sx_of(p->x), sy_of(p->y), size, size, p->rot,
                 u0, v0, u1, v1, r, g, b, a);
    }
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

static void draw_save_effects(void)
{
    draw_effects_pass(1);
}

static void draw_effects(void)
{
    draw_effects_pass(0);
}

static void draw_damage_numbers(void)
{
    for (int i = 0; i < MAX_DAMAGE_NUMBERS; i++) {
        const DamageNumber *d = &G.damage_numbers[i];
        if (!d->active) continue;
        /* currentFade is 0->1 over 0.2 s, remains 1 for the lifetime, then
         * falls 1->0 over the last 0.2 s.  UpdateAlpha uses fade^2 * .9^2. */
        float cf;
        if (d->t < 1.0f) {
            cf = d->t / 0.2f;
            if (cf > 1.0f) cf = 1.0f;
        } else {
            cf = (1.2f - d->t) / 0.2f;
            if (cf < 0.0f) cf = 0.0f;
        }
        float alpha = cf * cf * 0.81f;
        if (alpha <= 0.001f) continue;
        /* ScaleFadeIn 3->1 over the first 0.2 s, scaleFadeOut 1->.4 over
         * the final 0.2 s.  MeshA and MeshB split by offsetFade (0.5,0). */
        float scale = (d->t < 1.0f) ? 3.0f + (1.0f - 3.0f) * cf
                                    : 0.4f + (1.0f - 0.4f) * cf;
        float lerp = 1.0f - expf(-5.0f * d->t);
        float base_x = d->x + d->ox * lerp;
        float base_y = d->y + d->oy * lerp;
        char text[8];
        snprintf(text, sizeof(text), "%d", d->value);
        int n = (int)strlen(text);
        unsigned char a = (unsigned char)(alpha * 255.0f);
        if (!G.ui_damage_digits_ok || !G.ui_damage_digits.tex) {
            /* Text fallback for a data folder predating damage_digits.png.
             * The counter must never silently disappear. */
            float fs = 1.8f * scale;
            float tw = 8.0f * fs * (float)n;
            gfx_text(sx_of(base_x) - tw * 0.5f, sy_of(base_y) - fs * 4.0f,
                     text, fs, 255, 255, 255, a);
            continue;
        }
        /* The authored atlas cells are 112x180.  At 180 px per glyph the
         * prefab rendered ten times the intended size; the PC counter sits
         * around the 16-20 px key glyphs.  Keep the 112:180 aspect and a
         * 20 px settled height so the 3x pop still reads. */
        float adv = 12.6f * scale;
        float glyph_w = 12.4f * scale;
        float glyph_h = 20.0f * scale;
        for (int copy = 0; copy < 2; copy++) {
            float wx = base_x + (copy == 0 ? -0.5f : 0.5f) * (1.0f - cf);
            float cx = sx_of(wx);
            float cy = sy_of(base_y);
            float x0 = cx - adv * (float)n * 0.5f;
            for (int k = 0; k < n; k++) {
                int digit = text[k] - '0';
                if (digit < 0 || digit > 9) continue;
                float u0 = (float)digit / 10.0f;
                float u1 = (float)(digit + 1) / 10.0f;
                gfx_quad(G.ui_damage_digits.tex,
                         x0 + adv * (float)(k + 0.5f), cy,
                         glyph_w, glyph_h, 0, u0, 0, u1, 1,
                         255, 255, 255, a);
            }
        }
    }
}

/* PC TatieImage RectTransform: size 513x637, anchored (0,20) under the
 * screen-centre GameUIView, so its bottom edge is screen y=568.5.  This
 * 25 px correction intentionally replaces the earlier approved 593.5
 * portrait bottom; the Zamen_Effect child is anchored at local y=-27.9 and
 * moves with it. */
#define HUD_TATIE_RECT_H 637.0f
#define HUD_TATIE_BOTTOM 568.5f
#define HUD_ZAMEN_LOCAL_Y 27.9f

/* GameUiView's CanvasGroup multiplies every child's alpha. */
static unsigned char hud_group_a(unsigned char a)
{
    /* Capture CGs reuse the lever-gauge art outside GameUiView.  Do not carry
     * a faded gameplay HUD alpha into their own full-opacity gauge. */
    float group = (G.state == ST_PLAY) ? G.hud_canvas_alpha : 1.0f;
    float v = (float)a * group + 0.5f;
    if (v < 0.0f) v = 0.0f;
    if (v > 255.0f) v = 255.0f;
    return (unsigned char)v;
}

/* Draw one trimmed tatie frame inside GameUiView's authored 513x637 rect.
 * XOFF preserves each frame's own trim offset so breathing/hurt frames do
 * not drift sideways. */
static void draw_tatie_frame(PackTexture *t, int frame)
{
    if (!t || !t->tex || frame < 0 || frame > 46) return;
    float left = 135.7f - 513.0f * 0.5f + (float)TATIE_FRAME_XOFF[frame];
    float x0 = left, x1 = left + (float)t->w;
    float u0 = 0.0f, u1 = 1.0f;
    /* The authored portrait hangs off the left edge.  Crop the off-screen
     * part in texture space instead of submitting a negative-x quad: some
     * Vita drivers rasterise that clipped quad as a black card behind the
     * close-up even though the PNG is transparent. */
    if (x0 < 0.0f) { u0 = -x0 / (float)t->w; x0 = 0.0f; }
    if (x1 > VIEW_W) { u1 = 1.0f - (x1 - VIEW_W) / (float)t->w; x1 = VIEW_W; }
    if (x1 <= x0 || u1 <= u0) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    gfx_quad(t->tex, (x0 + x1) * 0.5f,
             HUD_TATIE_BOTTOM - (float)t->h * 0.5f, x1 - x0, (float)t->h,
             0, u0, 0, u1, 1, 255, 255, 255, hud_group_a(255));
}

static void draw_hud(void)
{
    /* GamePhaseView.effectRedSprite: DOTween alpha 0 -> 0.7 over 0.75 s,
     * yoyo-looping for the life of FunbariFlame.  It is a camera-space
     * full-screen SpriteRenderer, so it sits over the world and under HUD. */
    if (G.down_funbari > 0 && G.ui_effect_red_ok) {
        float ph = fmodf(G.time, 1.5f);
        /* DOTween's default Ease.OutQuad, reversed on the yoyo half. */
        float k;
        if (ph < 0.75f) {
            float u = ph / 0.75f;
            k = 1.0f - (1.0f - u) * (1.0f - u);
        } else {
            float u = (ph - 0.75f) / 0.75f;
            k = 1.0f - u * u;
        }
        gfx_quad(G.ui_effect_red.tex, VIEW_W * 0.5f, VIEW_H * 0.5f,
                 VIEW_W, VIEW_H, 0, 0, 0, 1, 1,
                 255, 255, 255, (unsigned char)(0.7f * k * 255.0f));
    }
    float hpf = (float)G.hp / (float)(G.maxhp > 0 ? G.maxhp : 1);
    if (hpf < 0.0f) hpf = 0.0f;
    if (hpf > 1.0f) hpf = 1.0f;

    if (G.ui_hud_ok) {
        /* GamePhaseView/GameUIView, exactly as authored:
         *   BackImg   267.3x539.7 at centre (134.0,272.8)
         *   TatieImage 513x637 at centre (135.7,250.0); its 306x628 art
         *   is cropped from the "tatie 0" frame at screen (132.2,254.5).
         *   HP backgrounds use the 230x66 sprites in 250.65x71.93 slots. */
        /* GameUiView's BackImg is not visible in the PC HUD: the live scene
         * remains behind the portrait.  Drawing hud_back.png here put a solid
         * purple panel behind Udonge's close-up that the PC does not have. */
        /* PC GameUiView.UpdateHpBarImage selects the tatie animation from the
         * player state: saimin/damege, then HP >70%, >=40%, or low.  Each
         * portrait keeps the same full 513x637 rect bottom edge; only the
         * trimmed transparent bounds change.  GamePhase only deactivates
         * tatieImage during a lever-gacha capture; Stage1Boss, Stage2Boss and
         * Stage3Boss hide it in their trigger, so it forms the large
         * foreground portrait until the boss fight begins. */
        {
            /* Stage1Boss, Stage2Boss and Stage3Boss set tatieImage.color to
             * clear in their on-trigger callback.  The requested Vita
             * behavior keeps the close-up in all three boss fights so the
             * same occlusion fade applies there; this intentionally does not
             * copy that one-shot PC hide. */
            PackTexture *portrait = &G.ui_hud_tatie;
            PackTexture *anim = NULL;
            int anim_first = 0, anim_count = 0, static_frame = 0;
            float anim_dur = 1.0f;
            if (G.saimin_t > 0 &&
                (G.ui_hud_tatie_saimin_ok || G.ui_tatie_saimin_ok)) {
                if (G.ui_hud_tatie_saimin_ok)
                    portrait = &G.ui_hud_tatie_saimin;
                static_frame = 38;
                if (G.ui_tatie_saimin_ok) {
                    anim = G.ui_tatie_saimin;
                    anim_first = 38;
                    anim_count = 7;
                    anim_dur = 0.71f;
                }
            } else if (G.damage_t > 0 && G.ui_hud_tatie_damage_ok) {
                /* GameUiView: the animator's damege portrait while the player
                 * is in Hirumi_1/Hirumi_2. */
                portrait = &G.ui_hud_tatie_damage;
                static_frame = 45;
            } else if (hpf > 0.7f) {
                /* GameUiView only blinks on clip "1" (HP>70%): in the first
                 * 0.1 s of a second roll Random.value > 0.75 once, and keep
                 * the blink until 95% of the second. */
                float ph1 = fmodf(G.time, 1.0f);
                if (ph1 < 0.1f && !G.hud_blink_flg) {
                    G.hud_blink_flg = 1;
                    if ((rand() % 100) >= 75) G.hud_blink_on = 1;
                }
                if (ph1 > 0.95f) {
                    G.hud_blink_flg = 0;
                    G.hud_blink_on = 0;
                }
                if (G.hud_blink_on) {
                    portrait = &G.ui_hud_tatie_blink;
                    static_frame = 10;
                    if (G.ui_tatie_blink_ok) {
                        anim = G.ui_tatie_blink;
                        anim_first = 10;
                        anim_count = 10;
                        anim_dur = 1.7f;
                    }
                } else {
                    static_frame = 0;
                    if (G.ui_tatie_idle_ok) {
                        anim = G.ui_tatie_idle;
                        anim_first = 0;
                        anim_count = 10;
                        anim_dur = 1.7f;
                    }
                }
            } else if (hpf >= 0.4f &&
                       (G.ui_hud_tatie_hurt_ok || G.ui_tatie_hurt_ok)) {
                if (G.ui_hud_tatie_hurt_ok)
                    portrait = &G.ui_hud_tatie_hurt;
                static_frame = 20;
                if (G.ui_tatie_hurt_ok) {
                    anim = G.ui_tatie_hurt;
                    anim_first = 20;
                    anim_count = 8;
                    anim_dur = 1.2f;
                }
            } else if (G.ui_hud_tatie_low_ok || G.ui_tatie_low_ok) {
                if (G.ui_hud_tatie_low_ok)
                    portrait = &G.ui_hud_tatie_low;
                static_frame = 28;
                if (G.ui_tatie_low_ok) {
                    anim = G.ui_tatie_low;
                    anim_first = 28;
                    anim_count = 10;
                    anim_dur = 1.5f;
                }
            }
            if (anim && anim_count > 0) {
                /* Animator.Play restarts when GameUiView changes clips; use
                 * the clip's first frame as the identity so a hit, health
                 * tier, blink or saimin transition starts at frame 0. */
                int clip_id = anim_first;
                if (clip_id != G.hud_anim_clip) {
                    G.hud_anim_clip = clip_id;
                    G.hud_anim_start = G.time;
                }
                float phase = fmodf(G.time - G.hud_anim_start, anim_dur);
                if (phase < 0.0f) phase += anim_dur;
                int fi = (int)(phase / anim_dur * (float)anim_count);
                if (fi < 0) fi = 0;
                if (fi >= anim_count) fi = anim_count - 1;
                draw_tatie_frame(&anim[fi], anim_first + fi);
            } else {
                G.hud_anim_clip = -1;
                draw_tatie_frame(portrait, static_frame);
            }
        }
        /* GameUiView/TatieImage/Zamen_Effect: 228x529 at anchored y -27.9.
         * The child centre is HUD_TATIE_BOTTOM - 637/2 + 27.9 = 277.9. */
        if (G.zamen_alpha > 0.0f && G.ui_zamen.tex) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            gfx_quad(G.ui_zamen.tex, 135.7f,
                     HUD_TATIE_BOTTOM - HUD_TATIE_RECT_H * 0.5f + HUD_ZAMEN_LOCAL_Y,
                     228.0f, 529.0f, 0, 0, 0, 1, 1,
                     255, 255, 255,
                     hud_group_a((unsigned char)(G.zamen_alpha * 255.0f + 0.5f)));
        }

    }
    draw_hp_bar_only();

    if (G.down && !(G.fade_pending == 4 || G.fade_state == 3)) {
        /* PC GamePhase: localScale.x = (SetCount - Count) / SetCount.  The
         * bar starts empty and fills with each left/right press.  When a hit
         * during the flaming-low-health Funbari window starts GameOver,
         * PhaseUpdate returns before touching LevarGachaView; the gauge was
         * already hidden by the rescue, so do not draw get-up prompts under
         * the GameOver fade. */
        float f = (float)G.down_presses /
                  (float)(G.down_need > 0 ? G.down_need : escape_press_need(5));
        draw_player_side_gauge(f, G.gauge_key_side);
    }
    if (G.saimin_t > 0) {
        /* Share the down-gauge clearance: the saimin gauge must not sit
         * under Tatie's hypnosis closeup either.  Raise it above the feet
         * and foreground during the Stage 3 boss hypnosis. */
        G.gauge_last_x = escape_gauge_cx();
        G.gauge_last_y = escape_gauge_cy(sy_of(G.py - PL_HH));
        float sf = (float)G.saimin_presses / 20.0f;
        draw_lever_gauge(G.gauge_last_x, G.gauge_last_y, sf,
                         G.gauge_key_side);
    }
    if (G.toast_t > 0) {
        float tw = gfx_text_width(G.toast, 1.8f);
        gfx_text((VIEW_W - tw) * 0.5f, 120, G.toast, 1.8f, 255, 255, 255,
                 (unsigned char)(G.toast_t > 0.4f ? 255 : (G.toast_t / 0.4f) * 255));
    }
}

/* PC PixelMplus text.  fate_font.png is the exact 10x24 ASCII atlas the PC
 * TextTable uses for its English localisation, so every menu/gallery string
 * is drawn from that atlas instead of the Vita's built-in font. */
static float pc_text_width(const char *s, float scale)
{
    if (!s) return 0.0f;
    return (float)strlen(s) * 10.0f * scale;
}

static void draw_pc_text(const char *s, float x, float y, float scale,
                         unsigned char r, unsigned char g, unsigned char b,
                         unsigned char a)
{
    if (!s) return;
    if (!G.ui_fate_font_ok || !G.ui_fate_font.tex) {
        gfx_text(x, y, s, scale, r, g, b, a);
        return;
    }
    float tw = (float)G.ui_fate_font.w;
    for (const char *p = s; *p; p++) {
        int code = (unsigned char)*p;
        if (code >= 32 && code <= 126) {
            int cell = code - 32;
            float u0 = (float)(cell * 10) / tw;
            float u1 = (float)(cell * 10 + 10) / tw;
            gfx_quad(G.ui_fate_font.tex, x + 5.0f * scale, y + 12.0f * scale,
                     10.0f * scale, 24.0f * scale, 0, u0, 0, u1, 1,
                     r, g, b, a);
        }
        x += 10.0f * scale;
    }
}

static void draw_pc_center(const char *s, float y, float scale,
                           unsigned char r, unsigned char g, unsigned char b,
                           unsigned char a)
{
    if (!s) return;
    float w = pc_text_width(s, scale);
    draw_pc_text(s, (VIEW_W - w) * 0.5f, y, scale, r, g, b, a);
}

static void draw_pc_text_shadow(float x, float y, const char *s, float scale,
                                unsigned char r, unsigned char g, unsigned char b,
                                unsigned char a)
{
    draw_pc_text(s, x + 1.0f, y + 1.0f, scale, 0, 0, 0,
                 (unsigned char)(a * 3 / 4));
    draw_pc_text(s, x, y, scale, r, g, b, a);
}

static void draw_pc_wrapped_lh_ex(const char *text, int shown, float x, float y,
                                  float scale, float maxw, float line_h, int shadow,
                                  unsigned char r, unsigned char g, unsigned char b,
                                  unsigned char a)
{
    if (!text || shown <= 0) return;
    int maxchars = (int)(maxw / (10.0f * scale));
    if (maxchars < 1) maxchars = 1;
    char line[512];
    /* A very wide box at a small scale would otherwise never wrap before the
     * buffer filled and write past it. */
    if (maxchars > (int)sizeof(line) - 1) maxchars = (int)sizeof(line) - 1;
    int n = 0, count = 0;
    float ly = y;
    for (const char *p = text; *p && count < shown; p++, count++) {
        char c = *p;
        if (c == '\n') {
            line[n] = '\0';
            if (shadow) draw_pc_text_shadow(x, ly, line, scale, r, g, b, a);
            else draw_pc_text(line, x, ly, scale, r, g, b, a);
            ly += line_h;
            n = 0;
            continue;
        }
        if (c == '\t') c = ' ';
        if (c < 32 || c > 126) continue;
        if (n >= maxchars) {
            int split = -1;
            for (int j = n - 1; j >= 0; j--) {
                if (line[j] == ' ') { split = j; break; }
            }
            if (split > 0) {
                line[split] = '\0';
                if (shadow) draw_pc_text_shadow(x, ly, line, scale, r, g, b, a);
                else draw_pc_text(line, x, ly, scale, r, g, b, a);
                ly += line_h;
                int rem = n - split - 1;
                if (rem > 0) memmove(line, line + split + 1, (size_t)rem);
                n = rem;
            } else {
                line[n] = '\0';
                if (shadow) draw_pc_text_shadow(x, ly, line, scale, r, g, b, a);
                else draw_pc_text(line, x, ly, scale, r, g, b, a);
                ly += line_h;
                n = 0;
            }
        }
        line[n++] = c;
    }
    if (n > 0) {
        line[n] = '\0';
        if (shadow) draw_pc_text_shadow(x, ly, line, scale, r, g, b, a);
                        else draw_pc_text(line, x, ly, scale, r, g, b, a);
    }
}

static void draw_pc_wrapped_ex(const char *text, int shown, float x, float y,
                               float scale, float maxw, int shadow,
                               unsigned char r, unsigned char g, unsigned char b,
                               unsigned char a)
{
    draw_pc_wrapped_lh_ex(text, shown, x, y, scale, maxw, 24.0f * scale,
                          shadow, r, g, b, a);
}

static void draw_pc_wrapped(const char *text, int shown, float x, float y,
                            float scale, float maxw,
                            unsigned char r, unsigned char g, unsigned char b,
                            unsigned char a)
{
    draw_pc_wrapped_ex(text, shown, x, y, scale, maxw, 1, r, g, b, a);
}

static void draw_pc_wrapped_lh(const char *text, int shown, float x, float y,
                               float scale, float maxw, float line_h,
                               unsigned char r, unsigned char g, unsigned char b,
                               unsigned char a)
{
    draw_pc_wrapped_lh_ex(text, shown, x, y, scale, maxw, line_h, 0,
                          r, g, b, a);
}

/* The PC title is a Timeline, not a still image: both logo canvases slide in
 * from the right, then the character/cave background fades up behind them.
 * The menu labels arrive last.  These ramps use the boot capture timings. */
static unsigned char fade_alpha(float t, float start, float dur)
{
    float x = (t - start) / dur;
    if (x <= 0.0f) return 0;
    if (x >= 1.0f) return 255;
    x = x * x * (3.0f - 2.0f * x);   /* smoothstep, like Unity's soft fades */
    return (unsigned char)(x * 255.0f);
}

/* The PC title logos fly in from the right on an ease-out curve.  The
 * boot capture starts UDONGE about 54 px right of its resting position and
 * settles in roughly 0.65 s; the cave logo follows a beat later. */
static float slide_offset(float t, float start, float dur, float amount)
{
    float x = (t - start) / dur;
    if (x <= 0.0f) return amount;
    if (x >= 1.0f) return 0.0f;
    float k = 1.0f - x;
    return amount * k * k;
}

static void draw_title(void)
{
    if (!G.ui_title_ok) {
        release_stage_art();
        restore_ui_after_stage();
    }
    if (G.ui_title_ok) {
        /* Exact PC title composition: Title_Base at 961x542, the English
         * "UDONGE in" / "Rape Cave Interspecies" sprites layered at their
         * Unity canvas positions, two options at x=738 and y=382/426. */
        /* PC boot capture: UDONGE fades in first, then the cave logo, then
         * the character art rises out of black, and only after that do the
         * menu labels appear.  Keep those stages separate; the original
         * Timeline tracks are all alpha fades on the title Images. */
                unsigned char bg_a = fade_alpha(G.title_anim, 1.25f, 0.70f);
        unsigned char logo1_a = fade_alpha(G.title_anim, 0.08f, 0.52f);
        unsigned char logo2_a = fade_alpha(G.title_anim, 0.55f, 0.52f);
        unsigned char sel_a = fade_alpha(G.title_anim, 2.55f, 0.45f);
        float logo1_dx = slide_offset(G.title_anim, 0.08f, 0.68f, 100.0f);
        float logo2_dx = slide_offset(G.title_anim, 0.55f, 0.68f, 120.0f);

        gfx_quad(G.ui_bg.tex, VIEW_W * 0.5f, VIEW_H * 0.5f, 960, 540,
                 0, 0, 0, 1, 1, 255, 255, 255, bg_a);
        if (G.ui_title_vignette_ok) {
            /* The PC title's 2D point light leaves the right side and the cave
             * ceiling considerably darker than the unlit Title_Base texture. */
            gfx_quad(G.ui_title_vignette.tex, VIEW_W * 0.5f, VIEW_H * 0.5f, 960, 540,
                     0, 0, 0, 1, 1, 255, 255, 255, bg_a);
        }
        /* The English title layers are full 961x542 canvases with the logo
         * already in its exact Unity canvas position; drawing the canvases
         * (instead of cropped sprites) keeps the cave logo directly under
         * UDONGE at every resolution.  Both logos fly in from the right, then
         * the background fades up behind them, matching the PC Timeline. */

        gfx_quad(G.ui_logo1.tex, VIEW_W * 0.5f + logo1_dx, VIEW_H * 0.5f, 960, 540,
                 0, 0, 0, 1, 1, 255, 255, 255, logo1_a);
        gfx_quad(G.ui_logo2.tex, VIEW_W * 0.5f + logo2_dx, VIEW_H * 0.5f, 960, 540,
                 0, 0, 0, 1, 1, 255, 255, 255, logo2_a);

        if (G.ui_menu3_ok && G.ui_menu_gallery.tex) {
            /* Start, Gallery, Options.  All three labels are the exact
             * PC PixelMplus TMP renders, so their size and letterforms
             * match each other instead of mixing a hand-scaled text call. */
            const PackTexture *labels[3] = {&G.ui_menu_start, &G.ui_menu_gallery,
                                            &G.ui_menu2};
            const float item_y[3] = {356.0f, 398.0f, 440.0f};
            for (int i = 0; i < 3; i++) {
                const PackTexture *l = labels[i];
                unsigned char item_a = fade_alpha(G.title_anim, 2.30f + i * 0.12f, 0.55f);
                unsigned char cr = (i == G.sel) ? 255 : 245;
                unsigned char cg = (i == G.sel) ? 226 : 245;
                unsigned char cb = (i == G.sel) ? 64 : 245;
                float label_h = 18.0f;
                if (l && l->tex) {
                    /* PC PixelMplus menu labels have a one-pixel black shadow. */
                    label_h = l->h;
                    gfx_quad(l->tex, 740 + l->w * 0.5f, item_y[i] + 2 + l->h * 0.5f,
                             l->w, l->h, 0, 0, 0, 1, 1, 0, 0, 0, item_a / 2);
                    gfx_quad(l->tex, 738 + l->w * 0.5f, item_y[i] + l->h * 0.5f,
                             l->w, l->h, 0, 0, 0, 1, 1, cr, cg, cb, item_a);
                } else {
                    draw_pc_text_shadow(738.0f, item_y[i], i == 0 ? "Start" :
                                        (i == 1 ? "Gallery" : "Options"),
                                        1.42f, cr, cg, cb, item_a);
                }
                if (i == G.sel && sel_a > 0) {
                    /* Centre the PC triangle on the selected label's actual
                     * glyph height instead of assuming an 18 px line. */
                    float ay = item_y[i] + label_h * 0.5f;
                    gfx_triangle(706, ay - 8, 706, ay + 8, 724, ay,
                                 255, 226, 64, sel_a);
                }
            }
            if (G.ui_version_ok && G.ui_version.tex) {
                /* VersonTxtView is right/bottom aligned at x=957.5, y=2.5
                 * in the PC 960x540 canvas.  Keep the label in that corner.
                 * version.png has 2 px transparent padding, and the 3's right
                 * column is made opaque, so the glyph is complete.  The owner
                 * requested a grey label; keep the font glyphs untouched and
                 * tint the white texture (160, 160, 160). */
                float vw = G.ui_version.w;
                float vh = G.ui_version.h;
                gfx_quad(G.ui_version.tex, 957.5f - vw * 0.5f + 2.0f,
                         528.0f + vh * 0.5f, vw, vh,
                         0, 0, 0, 1, 1, 160, 160, 160, 255);
            }
        } else {
            const char *items[3] = {"Start", "Gallery", "Options"};
            const float item_y[3] = {381.0f, 425.0f, 469.0f};
            for (int i = 0; i < 3; i++) {
                float y = item_y[i];
                unsigned char item_a = fade_alpha(G.title_anim, 2.30f + i * 0.12f, 0.55f);
                if (i == G.sel) {
                    gfx_triangle(706, y + 1, 706, y + 17, 724, y + 9,
                                 255, 226, 64, sel_a);
                    gfx_text2(736, y, items[i], 1.42f, 2.2f, 255, 226, 64, item_a);
                } else {
                    gfx_text2(736, y, items[i], 1.42f, 2.2f, 245, 245, 245, item_a);
                }
            }
        }
        return;
    }

    /* Fallback for data folders made by an older converter. */
    unsigned char menu_a = fade_alpha(G.title_anim, 1.15f, 0.80f);
    gfx_rect(0, 0, VIEW_W, VIEW_H, 10, 8, 16, 255);
    gfx_rect(0, 300, VIEW_W, 3, 120, 60, 160, 160);
    draw_pc_center("UDONGE", 120, 9.0f, 240, 220, 255, 255);
    draw_pc_center("IN INTERSPECIES CAVE", 220, 3.4f, 200, 170, 220, 255);
    draw_pc_center("PS VITA NATIVE PORT", 268, 1.6f, 150, 150, 170, 220);
    const char *items[3] = {"START", "GALLERY", "OPTIONS"};
    for (int i = 0; i < 3; i++) {
        unsigned char c = ((i == G.sel) ? 255 : 150) * menu_a / 255;
        float y = 330 + i * 42;
        if (i == G.sel && menu_a > 0) gfx_rect(300, y - 6, 360, 34, 60, 30, 80, menu_a / 2);
        draw_pc_center(items[i], y, 2.2f, c, c, 255, menu_a);
    }
    draw_pc_center("X CONFIRM   O BACK", 500, 1.2f, 120, 120, 140, menu_a);
}

static void draw_ui_label(const PackTexture *t, float x, float y,
                          unsigned char a)
{
    if (!t->tex) return;
    gfx_quad(t->tex, x + t->w * 0.5f, y + t->h * 0.5f, t->w, t->h,
             0, 0, 0, 1, 1, 255, 255, 255, a);
}

/* Approved Vita Start menu layout, matching build/game_pre_hp_test.c: the
 * 38 px "Menu" header at x=71, five 24 px rows left-aligned at x=155 with
 * 46.43 px spacing, and the 28x18 selector arrow 120 px left of the row. */
static void draw_overlay(const char *title, const char *sub);
static void draw_pause_menu(void)
{
    gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 190);
    if (!G.ui_pause_ok) {
        gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 190);
        static const char *items[5] = {
            "OPTIONS", "STAGE SELECT", "RESTART LEVEL",
            "EXIT TO MAIN MENU", "RESUME"
        };
        for (int i = 0; i < 5; i++) {
            char row[48];
            snprintf(row, sizeof(row), "%s%s", i == G.sel ? "> " : "  ", items[i]);
            draw_pc_center(row, 330 + i * 40, 2.0f, 255, 255, 255, 255);
        }
        return;
    }

    /* Approved Vita Start menu layout: five rows in the authored 46.43 px
     * rhythm, with the selector arrow on the selected row. */
    const float row_y[5] = {163.00f, 209.43f, 255.86f, 302.29f, 348.72f};
    draw_ui_label(&G.ui_pause_header, 71.0f, 53.0f - G.ui_pause_header.h * 0.5f, 255);
    for (int i = 0; i < 5; i++) {
        const PackTexture *l = &G.ui_pause_labels[i];
        if (!l->tex) continue;
        float y = row_y[i] - l->h * 0.5f;
        unsigned char r = 255, g = 255, b = 255;
        if (i == G.sel) { g = 255; b = 0; }
        /* The PC TMP labels carry a one-pixel dark drop shadow. */
        gfx_quad(l->tex, 156.0f + l->w * 0.5f, y + l->h * 0.5f + 2.0f,
                 l->w, l->h, 0, 0, 0, 1, 1, 0, 0, 0, 110);
        gfx_quad(l->tex, 155.0f + l->w * 0.5f, y + l->h * 0.5f,
                 l->w, l->h, 0, 0, 0, 1, 1, r, g, b, 255);
        if (i == G.sel && G.ui_pause_arrow.tex) {
            gfx_quad(G.ui_pause_arrow.tex, 135.0f, row_y[i],
                     28.0f, 18.0f, 0, 0, 0, 1, 1, r, g, b, 255);
        }
    }
}

/* Option screen, matched to the PC capture: the option labels use its 960x540
 * coordinates, the black control card sits at 440,56 and the Audio header is
 * expanded in place to BGM/SE.  The removed KeyConfig page is replaced by the
 * always-visible Vita mapping card. */
static void draw_option(void)
{
    if (G.ui_title_ok) {
        gfx_quad(G.ui_bg.tex, VIEW_W * 0.5f, VIEW_H * 0.5f, VIEW_W, VIEW_H,
                 0, 0, 0, 1, 1, 255, 255, 255, 255);
    } else {
        gfx_rect(0, 0, VIEW_W, VIEW_H, 8, 6, 12, 255);
    }
    /* PC uses a dimmed BackImage behind the left column and a black card. */
    gfx_rect(0, 0, VIEW_W, VIEW_H, 4, 3, 8, 216);

    if (!G.ui_option_ok) {
        draw_pc_center("OPTION", 120, 4.0f, 255, 226, 64, 255);
        draw_pc_center("Game data has no option labels.", 260, 1.8f, 220, 220, 230, 255);
        draw_pc_center("O  BACK", 340, 1.6f, 255, 255, 255, 255);
        return;
    }

    /* Left column, same coordinates as the PC capture. */
    draw_ui_label(&G.ui_opt_title, 27, 17, 255);
    draw_ui_label(&G.ui_opt_audio, 76, 67, 255);

    const float row_y[4] = {110.0f, 146.0f, 182.0f, 483.0f};
    for (int i = 0; i < 2; i++) {
        unsigned char cr = (i == G.opt_sel) ? 255 : 255;
        unsigned char cg = (i == G.opt_sel) ? 226 : 255;
        unsigned char cb = (i == G.opt_sel) ? 64 : 255;
        const PackTexture *label = (i == 0) ? &G.ui_opt_bgm : &G.ui_opt_se;
        float lx = (i == 0) ? 111.0f : 120.0f;
        gfx_quad(label->tex, lx + label->w * 0.5f, row_y[i] + label->h * 0.5f,
                 label->w, label->h, 0, 0, 0, 1, 1, cr, cg, cb, 255);
        if (i == G.opt_sel) {
            gfx_triangle(92, row_y[i] + 2, 92, row_y[i] + 16, 102, row_y[i] + 9,
                         255, 226, 64, 255);
        }
        /* The PC uses tiny left/right triangles around a white value. */
        gfx_triangle(205, row_y[i] + 1, 205, row_y[i] + 15, 197, row_y[i] + 8,
                     255, 255, 255, 255);
        gfx_triangle(270, row_y[i] + 1, 270, row_y[i] + 15, 278, row_y[i] + 8,
                     255, 255, 255, 255);
        char num[8];
        snprintf(num, sizeof(num), "%d", i == 0 ? G.bgm_volume : G.se_volume);
        gfx_text2(230, row_y[i], num, 1.15f, 1.8f, 255, 255, 255, 255);
    }

    /* Same PixelMplus TMP atlas and 24 px size as the BGM/SE labels.  The
     * action text names the state it switches to, so a locked gallery shows
     * "Unlock" and an unlocked gallery shows "Lock". */
    {
        const PackTexture *gallery = G.gallery_unlock_all ?
            &G.ui_opt_gallery_lock : &G.ui_opt_gallery_unlock;
        const char *action = G.gallery_unlock_all ?
            "Gallery : Lock" : "Gallery : Unlock";
        unsigned char gg = (G.opt_sel == 2) ? 226 : 255;
        unsigned char gb = (G.opt_sel == 2) ? 64 : 255;
        /* Align with the Audio header at x=76, not with the indented BGM/SE
         * rows.  The selector sits left of the label instead of over it. */
        if (gallery->tex) {
            gfx_quad(gallery->tex, 76.0f + gallery->w * 0.5f,
                     row_y[2] + gallery->h * 0.5f,
                     (float)gallery->w, (float)gallery->h,
                     0, 0, 0, 1, 1, 255, gg, gb, 255);
        } else {
            draw_pc_text(action, 76.0f, 179.0f, 1.0f, 255, gg, gb, 255);
        }
        if (G.opt_sel == 2) {
            gfx_triangle(62, row_y[2] + 2, 62, row_y[2] + 16,
                         72, row_y[2] + 9, 255, 226, 64, 255);
        }
    }

    if (G.opt_sel == 3) {
        gfx_triangle(92, row_y[3] + 2, 92, row_y[3] + 16, 102, row_y[3] + 9,
                     255, 226, 64, 255);
    }
    draw_ui_label(&G.ui_opt_back, 76, 483, 255);

    /* Persistent black KeyConfig card, exactly where the PC draws it. */
    gfx_rect(440, 56, 387, 426, 0, 0, 0, 255);
    gfx_rect(440, 56, 387, 3, 242, 242, 242, 255);
    gfx_rect(440, 479, 387, 3, 242, 242, 242, 255);
    gfx_rect(440, 56, 3, 426, 242, 242, 242, 255);
    gfx_rect(824, 56, 3, 426, 242, 242, 242, 255);
    draw_ui_label(&G.ui_opt_keybox, 467, 80, 255);

    if (G.ui_key_labels_ok) {
        draw_ui_label(&G.ui_key_close, 520, 132, 255);
        draw_pc_text("L1 / L2", 702, 132, 1.1f, 255, 255, 255, 255);

        draw_ui_label(&G.ui_key_jump, 520, 193, 255);
        draw_ui_label(&G.ui_key_ok, 520, 218, 255);
        draw_ui_label(&G.ui_key_cross, 702, 193, 255);

        draw_ui_label(&G.ui_key_menu, 520, 252, 255);
        draw_ui_label(&G.ui_key_start, 702, 252, 255);

        draw_ui_label(&G.ui_key_fire, 520, 344, 255);
        draw_ui_label(&G.ui_key_r1, 702, 344, 255);

        draw_ui_label(&G.ui_opt_back, 520, 428, 255);
        draw_ui_label(&G.ui_key_circle, 702, 428, 255);
    } else {
        gfx_text2(520, 132, "Close Attack", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(702, 132, "L1 / L2", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(520, 193, "Jump", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(702, 193, "Cross", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(520, 252, "Menu", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(702, 252, "Start", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(520, 344, "Fire", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(702, 344, "R1 / R2", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(520, 428, "Back", 1.0f, 1.5f, 255, 255, 255, 255);
        gfx_text2(702, 428, "Circle", 1.0f, 1.5f, 255, 255, 255, 255);
    }
}

/* Draw one baked PC OP/ED page up to the typewriter cursor.  The six images
 * are the exact 17.52 px PixelMplus render at x=41 y=44; completed lines are
 * revealed whole and only the current line uses the per-character scissor. */
static void draw_oped_baked(int ti, int shown)
{
    if (ti < 0 || ti >= 6 || !G.ui_oped_text_ok[ti] ||
        !G.ui_oped_text[ti].tex || shown <= 0) return;
    if (shown > GALLERY_OPED_CURSOR_N[ti])
        shown = GALLERY_OPED_CURSOR_N[ti];
    if (shown <= 0) return;
    const OpedCursor *cur = GALLERY_OPED_CURSORS[ti];
    int line = cur[shown - 1].line;
    int cx = cur[shown - 1].x;
    const PackTexture *im = &G.ui_oped_text[ti];
    if (line > 0) {
        gfx_scissor(OPED_TEXT_X, OPED_TEXT_Y,
                    OPED_TEXT_W, line * OPED_LINE_H);
        gfx_quad(im->tex, OPED_TEXT_X + im->w * 0.5f,
                 OPED_TEXT_Y + im->h * 0.5f,
                 (float)im->w, (float)im->h,
                 0, 0, 0, 1, 1, 255, 255, 255, 255);
        gfx_scissor_reset();
    }
    if (cx > 0) {
        if (cx > OPED_TEXT_W) cx = OPED_TEXT_W;
        gfx_scissor(OPED_TEXT_X, OPED_TEXT_Y + line * OPED_LINE_H,
                    cx, OPED_LINE_H);
        gfx_quad(im->tex, OPED_TEXT_X + im->w * 0.5f,
                 OPED_TEXT_Y + im->h * 0.5f,
                 (float)im->w, (float)im->h,
                 0, 0, 0, 1, 1, 255, 255, 255, 255);
        gfx_scissor_reset();
    }
}

/* Port prompt used by the opening and ending text scenes.  The uppercase X
 * stays the PixelMplus glyph; only the word changes. */
static void draw_oped_next_prompt(float t)
{
    if (t <= 1.2f) return;
    unsigned char a = (unsigned char)(fminf(1.0f, (t - 1.2f) * 2.0f) * 200.0f);
    draw_pc_text("X  Next", 41, 505, 1.2f, 235, 235, 245, a);
}

static void draw_story(void)
{
    gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
    const char *text = G.story_page ? G.story_text2 : G.story_text;
    if (G.story_page && G.ui_story2_ok) {
        gfx_quad(G.ui_story2.tex, VIEW_W * 0.5f, VIEW_H * 0.5f, 960, 540,
                 0, 0, 0, 1, 1, 255, 255, 255, 255);
    } else if (G.ui_story_ok) {
        gfx_quad(G.ui_story.tex, VIEW_W * 0.5f, VIEW_H * 0.5f, 960, 540,
                 0, 0, 0, 1, 1, 255, 255, 255, 255);
    }
    int ti = G.story_page ? 1 : 0;
    int shown = oped_typewriter(G.story_t, GALLERY_OPED_CURSOR_N[ti]);
    if (G.ui_oped_text_ok[ti] && G.ui_oped_text[ti].tex) {
        draw_oped_baked(ti, shown);
    } else {
        size_t n = strlen(text);
        if (shown > (int)n) shown = (int)n;
        draw_pc_wrapped_lh(text, shown, 41.0f, 44.0f, 0.73f, 883.0f, 19.0f,
                           255, 255, 255, 255);
    }
    draw_oped_next_prompt(G.story_t);
}

static void draw_select_shots(void)
{
    for (int i = 0; i < g_nselect_shots; i++) {
        SelectShot *s = &g_select_shots[i];
        int tex = -1;
        float aw = 0.0f, ah = 0.0f;
        if (actor_frame("bullet/udonge", s->age, &tex, &aw, &ah)) {
            float angle = -atan2f(s->vy, s->vx);
            gfx_quad(g_actors.tex[tex].tex, floorf(s->x), floorf(s->y),
                     floorf(aw * PPU), floorf(ah * PPU), angle,
                     0, 0, 1, 1, 255, 255, 255, 255);
        } else {
            gfx_rect(s->x - 5.0f, s->y - 5.0f, 10, 10,
                     255, 230, 120, 255);
        }
    }
}

static void draw_select(void)
{
    /* Exact PC StageSelect scene (level2) in its 960x540 canvas:
     *   camera (-0.69, -0.49), base size 2.7 -> 100 px per world unit.
     *   backdrop centres x = -3.084741, -0.670, 1.738; size 242x500.
     *   stand centres x = -2.589527, -0.174786, 2.233214; y = -0.741967.
     *   labels at canvas anchors (237,45), (483,45), (720,45);
     *   start prompts at (243.5,498), (487,498), (722,498). */
    static const float back_cx[3] = {240.526f, 482.000f, 722.800f};
    static const float label_x[3] = {237.0f, 483.0f, 720.0f};
    static const float go_x[3] = {243.5f, 487.0f, 722.0f};
    const float back_y = 288.00f;

    gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
    if (G.ui_stage_ok) {
        int n = available_stages();
        if (G.sel >= n) G.sel = n > 0 ? n - 1 : -1;
        int sel = G.sel;
        float anim = G.select_transition ? G.select_anim_t : 0.0f;
        if (anim > 1.0f) anim = 1.0f;
        float slide = anim * 575.0f;
        float text_slide = anim * 540.0f;

        /* Approved stage-select layout: all three banners are always shown so
         * the scene keeps its intended row.  Only the walkable stands are
         * limited to unlocked stages. */
        for (int i = 0; i < 3; i++) {
            float mix = G.select_mix[i];
            float cx = back_cx[i];
            /* Only the stand takes the player's weight; the stage artwork
             * behind it stays put.  It still slides on the start transition. */
            float cy = back_y + ((i == sel) ? slide : 0.0f);
            unsigned char a = (unsigned char)(120.0f + 135.0f * mix);
            if (G.ui_stage_panel[i].w > 0) {
                gfx_quad(G.ui_stage_panel[i].tex, cx, cy, 242, 500,
                         0, 0, 0, 1, 1, 255, 255, 255, a);
            }
        }
        for (int i = 0; i < n && i < 3; i++) {
            float mix = G.select_mix[i];
            float cx = STAGE_STAND_CX[i];
            /* SpriteRenderer uses the authored pivot, not the transform centre.
             * Stage2/3 pivots sit above their 0.5 centre, so their art is
             * 5.4/8.3 px higher than a centred draw would put it. */
            float cy = STAGE_STAND_CY[i] -
                       (0.5f - STAGE_STAND_PIVOT_Y[i]) * STAGE_STAND_H[i] +
                       7.0f * mix + ((i == sel) ? slide : 0.0f);
            if (G.ui_stage_stand[i].w > 0) {
                /* PC Stage1Stand/2/3 all have m_FlipY=false, so draw the
                 * source upright; the one-way edge stays on the same PC
                 * surface line used by the jump/landing physics. */
                gfx_quad(G.ui_stage_stand[i].tex, cx, cy,
                         STAGE_STAND_W[i], STAGE_STAND_H[i], 0, 0, 0, 1, 1,
                         255, 255, 255, 255);
            }
        }
        /* GallaryImage: the authored floor sign exists only after a clear
         * (StageSelectBase sets the object active when ClearStageId > 0).
         * Its hop is GallaryInView's DOMoveY yoyo tween. */
        if (clear_count() > 0 && G.ui_stage_sign.w > 0) {
            gfx_quad(G.ui_stage_sign.tex, STAGE_GALLERY_SIGN_CX,
                     STAGE_GALLERY_SIGN_CY + STAGE_GALLERY_SIGN_DRAW_DY -
                     G.select_gallery_hop * PPU,
                     (float)G.ui_stage_sign.w, (float)G.ui_stage_sign.h,
                     0, 0, 0, 1, 1, 255, 255, 255, 255);
        }
        /* The PC label textures are Japanese TMP sprites.  Render the same
         * stage names from the game's English TextTable instead. */
        static const char *select_names[3] = {
            "TENTACLE CAVE", "HAKUWAKU LAKE", "WILL-O-WISP PLAINS"
        };
        for (int i = 0; i < 3; i++) {
            float ty = 46.0f + ((i == sel) ? floorf(text_slide) : 0.0f);
            float tw = pc_text_width(select_names[i], 1.0f);
            /* Native 10x24 cells at whole-pixel coordinates: no fractional
             * scaling or two-pass shadow, so the banner lettering stays crisp
             * like the PC font atlas.  All three labels use the same 8 px gap
             * from the top of their banner. */
            draw_pc_text(select_names[i],
                         floorf(label_x[i] - tw * 0.5f), ty, 1.0f,
                         255, 255, 255, 255);
        }

        /* The player is a living actor on this screen.  At rest use the exact
         * udonge_Stand image from the PC scene; while running use the untouched
         * 12-fps player run animation at the same 1.513x scale. */
        float px = G.select_px;
        /* select_py is the sole feet position.  On a stand it follows the
         * one-way edge (including the PC 7 px lower-stand tween). */
        float base_y = G.select_py - 75.65f + slide;
        int drew = 0;
        const char *clip = NULL;
        float at = 0.0f;
        if (select_action_active()) {
            at = G.select_pstate_t;
            if (G.select_pstate == PS_SHOT_STAND) clip = "pl/shot_stand";
            else if (G.select_pstate == PS_SHOT_RUN) clip = "pl/run_attack1";
            else if (G.select_pstate == PS_SHOT_AIR) clip = "pl/shot_air";
            else if (G.select_pstate == PS_ATK1) clip = "pl/attack1";
            else if (G.select_pstate == PS_ATK2) clip = "pl/attack2";
            else if (G.select_pstate == PS_JUMP_ATK) clip = "pl/jump_attack";
        }
        if (!clip && !G.select_on_ground) {
            clip = "pl/jump";
            at = G.select_vy < -150.0f ? 0.0f : (G.select_vy > 150.0f ? 0.17f : 0.085f);
        } else if (!clip && G.select_walking) {
            clip = "pl/run";
            at = G.select_walk_t;
        }
        if (clip) {
            int wtex = -1;
            float aw = 0.0f, ah = 0.0f;
            Stage *pstage = NULL;
            if (player_frame(clip, at, &wtex, &aw, &ah, &pstage)) {
                float scale = 1.0f;
                /* Player packs store world-unit rects (Stand is 1.34x1.65).
                 * The idle fallback already converted with PPU; the moving,
                 * airborne and attack paths must do the same or the quad is
                 * a single screen pixel. */
                float dh = ah * scale * PPU;
                float dw = aw * scale * PPU;
                float ppx, ppy;
                player_pivot(clip, &ppx, &ppy);
                float cx = px + (0.5f - ppx) * dw * G.select_move_dir;
                gfx_quad(pstage->tex[wtex].tex, cx,
                         G.select_py + (ppy - 0.5f) * dh + slide,
                         dw * (float)G.select_move_dir, dh, 0, 0, 0, 1, 1,
                         255, 255, 255, 255);
                drew = 1;
            }
        }
        if (!drew) {
            int stex = -1;
            float saw = 0.0f, sah = 0.0f;
            Stage *pstage = NULL;
            if (player_frame("pl/stand", 0.0f, &stex, &saw, &sah, &pstage)) {
                float dh = sah * PPU;
                float dw = saw * PPU;
                float ppx, ppy;
                player_pivot("pl/stand", &ppx, &ppy);
                float cx = px + (0.5f - ppx) * dw * G.select_move_dir;
                gfx_quad(pstage->tex[stex].tex, cx,
                         G.select_py + (ppy - 0.5f) * dh + slide,
                         dw * (float)G.select_move_dir, dh, 0, 0, 0, 1, 1,
                         255, 255, 255, 255);
                drew = 1;
            }
        }
        if (!drew && G.ui_stage_char.w > 0) {
            /* udonge_Stand: trimmed 73x135 texture at screen (105.3,461.2),
             * 83.3x151.3, feet on the 536.8 px floor. */
            gfx_quad(G.ui_stage_char.tex, px, base_y, 83.3f, 151.3f,
                     0, 0, 0, 1, 1, 255, 255, 255, 255);
        }

        draw_select_shots();
        draw_attack_effect(G.select_muzzle_x, G.select_muzzle_y,
                           G.select_muzzle_t, G.select_muzzle_flip);

        /* The start prompt is Canvas UI on PC, so it draws over the world
         * player rather than behind her legs.  The PC sprite is Japanese;
         * use a clear English prompt at the same anchor. */
        for (int i = 0; i < n && i < 3; i++) {
            float mix = G.select_mix[i];
            if (mix <= 0.01f) continue;
            float gy = 490.0f + ((i == sel) ? floorf(text_slide) : 0.0f);
            const char *go = "PRESS X TO START";
            float gw = pc_text_width(go, 1.0f);
            draw_pc_text(go, floorf(go_x[i] - gw * 0.5f), gy, 1.0f,
                         255, 235, 120,
                         (unsigned char)(mix * 255.0f));
        }

        if (anim > 0.0f) {
            float fade = anim > 0.72f ? (anim - 0.72f) / 0.28f : 0.0f;
            if (fade > 1.0f) fade = 1.0f;
            if (fade > 0.0f)
                gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0,
                         (unsigned char)(fade * 255.0f));
        }
        return;
    }

    /* Fallback only for an old data folder. */
    draw_pc_center(STAGE_NAMES[G.sel >= 0 ? G.sel : 0], 250, 1.6f, 240, 220, 255, 255);
    draw_pc_center("X START   O BACK", 500, 1.2f, 130, 130, 150, 200);
}

static void draw_overlay(const char *msg, const char *sub)
{
    gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 190);
    draw_pc_center(msg, 200, 4.2f, 255, 255, 255, 255);
    if (sub) draw_pc_center(sub, 290, 1.8f, 210, 210, 220, 255);
}

/* Draw a prefix of the PC GameOver TMP paragraph using the same word-wrapping
 * rules (m_enableWordWrapping=1, a 405x233 box, font size 20).  The built-in
 * Vita font is monospaced, so width is exact and predictable. */
/* One row of the PixelMplus20 atlas is 10x24 px.  Drawing cell-by-cell
 * preserves the PC TMP typewriter (one character every three 60 Hz frames);
 * the old built-in Vita font was a different typeface. */
static void draw_fate_line(const char *line, int n, float x, float y)
{
    if (!G.ui_fate_font_ok || !G.ui_fate_font.tex) return;
    float tw = (float)G.ui_fate_font.w;
    for (int i = 0; i < n; i++) {
        int code = (unsigned char)line[i];
        if (code < 32 || code > 126) continue;
        int cell = code - 32;
        float u0 = (float)(cell * 10) / tw;
        float u1 = (float)(cell * 10 + 10) / tw;
        gfx_quad(G.ui_fate_font.tex, x + 5.0f, y + 12.0f, 10.0f, 24.0f,
                 0, u0, 0, u1, 1, 255, 255, 255, 255);
        x += 10.0f;
    }
}

static void draw_fate_text(const char *text, int shown, float x, float y,
                           float maxw)
{
    if (!text || shown <= 0) return;
    char line[512];
    int n = 0;
    float ly = y;
    int count = 0;
    for (const char *p = text; *p && count < shown; p++, count++) {
        char c = *p;
        if (c == '\n') {
            line[n] = '\0';
            draw_fate_line(line, n, x, ly);
            ly += 24.0f;
            n = 0;
            continue;
        }
        if (n > 0 && ((float)(n + 1) * 10.0f > maxw ||
                      n >= (int)sizeof(line) - 1)) {
            int split = -1;
            for (int j = n - 1; j >= 0; j--) {
                if (line[j] == ' ') { split = j; break; }
            }
            if (split > 0) {
                line[split] = '\0';
                draw_fate_line(line, split, x, ly);
                ly += 24.0f;
                int rem = n - split - 1;
                if (rem > 0) memmove(line, line + split + 1, (size_t)rem);
                n = rem;
            } else {
                line[n] = '\0';
                draw_fate_line(line, n, x, ly);
                ly += 24.0f;
                n = 0;
            }
        }
        if (c >= 32 && c <= 126) line[n++] = c;
        else if (c == '\t') line[n++] = ' ';
    }
    if (n > 0) {
        line[n] = '\0';
        draw_fate_line(line, n, x, ly);
    }
}

/* Exact prefab RectTransforms from GameOverScrDB.  Each GameOver result is
 * instantiated at FuckPrefabPostion (canvas pivot 303,293) with these sizes,
 * pivots and local anchored offsets. */
static void gameover_rect_for(int id, float *w, float *h,
                              float *px, float *py, float *ax, float *ay)
{
    *w = 644.0f; *h = 533.0f;
    *px = 0.4687106f; *py = 0.4508371f;
    *ax = 0.0f; *ay = 0.0f;
    switch (id) {
    case 0:
        *w = 533.0f; *h = 473.0f;
        *px = 0.6135591f; *py = 0.4199757f;
        break;
    case 1:
        *w = 461.0f; *h = 485.0f;
        *px = 0.5524213f; *py = 0.6562452f;
        *ax = 0.2580872f; *ay = 0.3271122f;
        break;
    case 2:
        *w = 533.0f; *h = 473.0f;
        *px = 0.5f; *py = 0.5f;
        break;
    case 3:
        *w = 957.0f; *h = 533.0f;
        *px = 0.3155810f; *py = 0.4545504f;
        *ax = 0.2350159f; *ay = 0.4283085f;
        break;
    case 4:
        *w = 533.0f; *h = 473.0f;
        *px = 0.5220941f; *py = 0.4827638f;
        break;
    default:
        break;
    }
}

/* PC TopWin: 957x540, pivot 0.5, anchored at the canvas centre (480,270).
 * It is deliberately not the 960x544 render surface; keeping the authored
 * size is what makes the cave opening line up with every prefab. */
static void draw_gameover_frame(void)
{
    if (!G.ui_gameover_frame_ok) return;
    /* TopWin's UI Image is a Simple 957x540 rect with PreserveAspect off, so
     * the PC renderer stretches its 957x533 sprite to the authored rect. */
    gfx_quad(G.ui_gameover_frame.tex, 480.0f, 270.0f, 957.0f, 540.0f,
             0, 0, 0, 1, 1, 255, 255, 255, 255);
}

/* Draw one animated GameOver prefab at its exact PC RectTransform. */
static int draw_gameover_cg(int id, int tex)
{
    if (tex <= 0) return 0;
    float w, h, px, py, ax, ay;
    gameover_rect_for(id, &w, &h, &px, &py, &ax, &ay);
    float pivot_x = 303.0f + ax;
    float pivot_y = 293.0f - ay;
    float cx = pivot_x + w * (0.5f - px);
    float cy = pivot_y + h * (py - 0.5f);
    /* RedSlime's 644x533 rect holds 604 px of art; the PC prefab uses the
     * sheet's own 604 px width instead of widening it by 6.6%. */
    float dw = (id == 8) ? 604.0f : w;
    gfx_quad(tex, cx, cy, dw, h, 0, 0, 0, 1, 1,
             255, 255, 255, 255);
    return 1;
}

/* PC GameStartTxt: same 405.59x233.2 box, top-left (537.3,123.4), and the
 * same one-character-per-three-frames reveal (20 chars/s) in every result
 * and gallery loss scene. */
static void draw_gameover_fate(int id, float t)
{
    const char *fate = (id >= 0 && id <= 16) ? G.go_text[id] : "";
    /* No invented English line: the PC Table string is the only text. */
    if (!fate[0]) return;
    /* GameOverSceneBase fades for 0.5 s, then GameOverSelectPhase starts
     * appending one character every three 60 Hz frames. */
    int shown = (int)((t - 0.50f) * 20.0f);
    if (shown < 0) shown = 0;
    if (shown > (int)strlen(fate)) shown = (int)strlen(fate);
    draw_fate_text(fate, shown, 537.3f, 123.4f, 405.0f);
}

static int load_gameover_static(int id)
{
    if (id < 0 || id > 16) return 0;
    if (G.ui_gameover_ok[id]) return 1;
    if (G.ui_gameover_tried[id]) return 0;
    G.ui_gameover_tried[id] = 1;
    char name[32];
    snprintf(name, sizeof(name), "go_%d.png", id);
    G.ui_gameover_ok[id] = ui_file(name, &G.ui_gameover[id]);
    if (!G.ui_gameover_ok[id]) {
        /* One gameover attempt must not permanently disable the still; a
         * later scene has the stage released and can try again. */
        G.ui_gameover_tried[id] = 0;
    }
    return G.ui_gameover_ok[id];
}

static void draw_gameover(void)
{
    int id = G.gameover_id;
    if (id < 0 || id > 16) id = 0;
    gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);

    int drawn = 0;
    if (G.go_loaded) {
        int first = 0, count = 0, loop = 1;
        float fps = 12.0f;
        if (pack_stream_anim(&G.go_stage, "h/base", &first, &count, &fps, &loop) &&
            count > 0) {
            int idx = (int)(G.time * fps);
            idx = loop ? (idx % count) : (idx < count ? idx : count - 1);
            PackTexture t;
            memset(&t, 0, sizeof(t));
            if (!pack_stream_frame(&G.go_stage, first + idx, &t) &&
                G.go_last_tex) {
                /* Hold the last authored frame instead of blinking black if
                 * the texture cache is briefly under pressure. */
                t.tex = G.go_last_tex;
                t.w = G.go_last_w;
                t.h = G.go_last_h;
            }
            if (t.tex) {
                G.go_last_tex = t.tex;
                G.go_last_w = t.w;
                G.go_last_h = t.h;
                drawn = draw_gameover_cg(id, t.tex);
            }
        }
    }
    if (!drawn && id >= 0 && id <= 16 && G.ui_gameover_ok[id])
        draw_gameover_cg(id, G.ui_gameover[id].tex);

    draw_gameover_frame();

    draw_gameover_fate(id, G.time);

    /* SelectLayout upper-left, 273.77x34.99 labels, 4.08 px spacing.  The
     * selector is the label origin shifted by (-25,-13). */
    const char *labels[2] = {"Continue", "Back to the Stage Selection"};
    int count = 2;
    if (G.gallery_gameover) {
        labels[0] = "Back to the Gallery";
        count = 1;
    }
    for (int i = 0; i < count; i++) {
        float y = 370.4f + 39.07f * (float)i;
        /* GameOverSelectView.selectTextColor = Color.yellow (1,1,0). */
        unsigned char r = 255, g = 255;
        unsigned char b = (i == G.sel) ? 0 : 255;
        draw_pc_text_shadow(658.6f, y, labels[i], 1.0f, r, g, b, 255);
        if (i == G.sel) {
            /* textSelecter is the authored Option_Select Image sprite at the
             * label position + (-25,-13), 28x18, tinted selectTextColor. */
            if (G.ui_pause_arrow.tex) {
                gfx_quad(G.ui_pause_arrow.tex, 633.6f, y + 13.0f,
                         28.0f, 18.0f, 0, 0, 0, 1, 1,
                         255, 255, 0, 255);
            }
        }
    }
}

static void draw_ui_full(const PackTexture *t, unsigned char a)
{
    if (!t->tex) return;
    gfx_quad(t->tex, VIEW_W * 0.5f, VIEW_H * 0.5f, VIEW_W, VIEW_H,
             0, 0, 0, 1, 1, 255, 255, 255, a);
}

/* The clear art and the ending/credits pages are authored on the PC's
 * 960x540 canvas.  Do not stretch them to 544: draw them 1:1 from the top so
 * the baked STAGE CLEAR logo and closing credits keep their exact texels.
 * The 4 px below the canvas is black, which is already the page background. */
static void draw_ui_540(const PackTexture *t, unsigned char a)
{
    if (!t->tex) return;
    gfx_quad(t->tex, VIEW_W * 0.5f, 270.0f, 960.0f, 540.0f,
             0, 0, 0, 1, 1, 255, 255, 255, a);
}

static unsigned int clear_sparkle_hash(unsigned int x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static float clear_sparkle_rand(unsigned int key)
{
    return (float)(clear_sparkle_hash(key) & 0x00ffffffu) / 16777215.0f;
}

/* PC level10 ConfettiRain: looping box emitter at 35 particles/s, start speed
 * 0, lifetime 0.5..2.77 s, and animationType SingleRow on atlas_big_modular row
 * 2 (the authored four-point twinkle frames 0..7).  Its material is
 * atlas_big_modular_AB: SrcBlend=5 (SrcAlpha), DstBlend=10 (OneMinusSrcAlpha),
 * not additive.  Size over life reaches full at 9.9%, then shrinks to 44.9%.
 * Start colour is the serialized six-key gradient below (pink-lavender birth,
 * white through most of the life); ColorModule fades alpha in to 72.2% and out
 * at the end.  The capture shows 2..6 px sparks, not screen-sized stars.
 * A deterministic emitter keeps the scene identical every launch without the
 * Unity ParticleSystem runtime. */
#define CLEAR_SPARKLE_PX 8.0f

typedef struct { float t, r, g, b; } ClearSparkleColorKey;
static const ClearSparkleColorKey clear_sparkle_colors[] = {
    {0.0000f, 1.0000f, 0.7311f, 0.9665f},
    {0.2304f, 1.0000f, 0.7311f, 0.9665f},
    {0.2408f, 1.0000f, 1.0000f, 1.0000f},
    {0.5392f, 1.0000f, 1.0000f, 1.0000f},
    {0.5466f, 0.9246f, 0.0000f, 1.0000f},
    {0.7667f, 1.0000f, 1.0000f, 1.0000f},
    {1.0000f, 1.0000f, 0.6745f, 0.9974f},
};

static void clear_sparkle_color(float u, unsigned char *r, unsigned char *g,
                                unsigned char *b)
{
    const int n = (int)(sizeof(clear_sparkle_colors) /
                        sizeof(clear_sparkle_colors[0]));
    if (u <= clear_sparkle_colors[0].t) u = 0.0f;
    if (u > 1.0f) u = 1.0f;
    int i = 0;
    while (i + 1 < n && u > clear_sparkle_colors[i + 1].t) i++;
    const ClearSparkleColorKey *a = &clear_sparkle_colors[i];
    const ClearSparkleColorKey *c = &clear_sparkle_colors[i < n - 1 ? i + 1 : i];
    float span = c->t - a->t;
    float f = span > 0.00001f ? (u - a->t) / span : 0.0f;
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    *r = (unsigned char)(255.0f * (a->r + (c->r - a->r) * f) + 0.5f);
    *g = (unsigned char)(255.0f * (a->g + (c->g - a->g) * f) + 0.5f);
    *b = (unsigned char)(255.0f * (a->b + (c->b - a->b) * f) + 0.5f);
}

static void draw_clear_sparkles(void)
{
    GLuint modular = G.ui_effect_modular.tex;
    if (modular) {
        static const float sz_t[3] = {0.0f, 0.098657f, 1.0f};
        static const float sz_v[3] = {0.0f, 1.0f, 0.448529f};
        int newest = (int)floorf(G.time * 35.0f);
        int oldest = (int)floorf((G.time - 2.77f) * 35.0f) - 1;
        if (oldest < 0) oldest = 0;
        /* atlas_big_modular_AB is a normal alpha material. */
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        for (int k = oldest; k <= newest; k++) {
            unsigned int key = (unsigned int)k * 0x27d4eb2du + 0x434f4e46u;
            float life = 0.5f + 2.27f * clear_sparkle_rand(key + 1u);
            float age = G.time - (float)k / 35.0f;
            if (age < 0.0f || age > life) continue;
            float u = age / life;
            /* ConfettiRain (level10) is a Box emitter (shape type 5) with
             * shape scale 6.139891 x 3.447294 under the prefab's 0.2
             * transform scale.  Its camera is orthographic with size 0.3375
             * over 540 px, i.e. 800 px per world unit, so the authored box is
             * 982.4 x 551.6 px centred at (484.8, 276.4) - not the 100 PPU
             * used for gameplay sprites.  Seed inside that exact box. */
            float x = -6.4f + 982.4f * clear_sparkle_rand(key + 2u);
            float y = 0.6f + 551.6f * clear_sparkle_rand(key + 3u);
            /* The reference's star core is only a few pixels; the
             * size-over-life curve below peaks at 1.0. */
            float size = CLEAR_SPARKLE_PX *
                         (u < sz_t[1] ? (u / sz_t[1]) * sz_v[1] :
                          sz_v[1] + (u - sz_t[1]) /
                          (sz_t[2] - sz_t[1]) *
                          (sz_v[2] - sz_v[1]));
            int frame = (int)(u * 7.999f);
            if (frame < 0) frame = 0;
            if (frame > 7) frame = 7;
            /* ConfettiRain ColorModule has three alpha keys: full alpha at
             * 0 and 72.2%, then fade to zero at the end (atime 0/47336/
             * 65535, key alphas 1/1/0).  It does not fade in. */
            float cf = (u < 0.7223f) ? 1.0f :
                       ((1.0f - u) / (1.0f - 0.7223f));
            if (cf < 0.0f) cf = 0.0f;
            unsigned char a = (unsigned char)(255.0f * cf + 0.5f);
            unsigned char r, g, b;
            clear_sparkle_color(u, &r, &g, &b);
            gfx_quad(modular, x, y, size, size, 0,
                     (float)frame / 8.0f, 2.0f / 8.0f,
                     (float)(frame + 1) / 8.0f, 3.0f / 8.0f,
                     r, g, b, a);
        }
        return;
    }

    /* Fallback for data folders without effect_modular.png. */
    for (int i = 0; i < 84; i++) {
        unsigned int h = clear_sparkle_hash((unsigned int)i * 747796405u +
                                            1013904223u);
        float x = 8.0f + (float)((h >> 7) % 944u);
        float y = 8.0f + (float)((h >> 19) % 520u);
        float phase = fmodf(G.time * 0.63f + (float)((h >> 3) % 97u) / 97.0f,
                            1.0f);
        float tw = 0.5f + 0.5f * sinf(phase * 6.2831853f);
        float size = 1.0f + (float)((h >> 11) & 3u);
        unsigned char a = (unsigned char)((0.25f + 0.75f * tw) * 255.0f);
        unsigned char r = 255, g = 255, b = 255;
        if (h & 0x10000u) { r = 224; g = 196; b = 255; }
        if (i % 11 == 0) {
            float s = size + 2.0f;
            gfx_rect(x - s * 1.6f, y, s * 3.2f, s, r, g, b, a);
            gfx_rect(x, y - s * 1.6f, s, s * 3.2f, r, g, b, a);
        } else {
            gfx_rect(x, y, size, size, r, g, b, a);
        }
    }
}

/* Final StageClear composition.  PC level10 sorting orders are Canvas=100,
 * ConfettiRain renderer=111, GalleryLayout=150 and CanvasGrp=300.  Draw in
 * that order, not in hierarchy order: background/door/prompt (Canvas),
 * sparkles, unlocked rows, then the title/Udonge/white mask. */
static float clear_clip01(float t, float duration);

static void draw_clear_background(void)
{
    /* The tunnel/light-door art is authored as opaque UI, not an additive
     * light.  Set the blend explicitly: vitaGL keeps the previous screen's
     * blend state across frames, and an additive state left by an effect makes
     * the door light wash out on hardware while the desktop GL path happens to
     * have the normal state. */
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4ub(255, 255, 255, 255);
    draw_ui_540(&G.ui_clear_bg, 255);
    draw_ui_540(&G.ui_clear_door, 255);
}

static void draw_clear_actors(void)
{
    /* CanvasGrp child order in PC level10 is Clear, UdongeTatie, White.
     * Clear (result_clear) is the static "STAGE CLEAR" image: it has no
     * Animator and no timeline binding, and its Image alpha is 1.  Only the
     * StageClear child of White (result_clear_2, the offset shadow) has the
     * Recorded (1) x -42 -> -65.5 / alpha 0 -> 1 track.  Draw the main image
     * at the canvas centre and leave the track to the masked shadow pass. */
    draw_ui_540(&G.ui_clear_title, 255);
    draw_ui_540(&G.ui_clear_udonge, 255);
}

static float clear_clip01(float t, float duration)
{
    if (duration <= 0.0001f) return 1.0f;
    t /= duration;
    if (t < 0.0f) return 0.0f;
    if (t > 1.0f) return 1.0f;
    return t;
}

/* Canvas sorting order 100: TMP prompt, behind ConfettiRain. */
static void draw_clear_prompt(void)
{
    static const char *const prompt = "Press X to continue.";
    float pt = clear_clip01(G.time, 4.0f);
    float scale = 1.44f;
    float pw = pc_text_width(prompt, scale);
    float px = 958.0f - pw + 100.0f * (1.0f - pt);
    unsigned char pa = (unsigned char)(pt * 255.0f);
    draw_pc_text(prompt, floorf(px), 495.0f, scale,
                 255, 255, 255, pa);
}

/* GalleryLayout sorting order 150.  The localized ObjectTable sprites already
 * contain the icon, quoted name and "Has been Unlocked in the Gallery".  PC
 * level10 creates the rows as GallaryImage3/2/1, so row c ("Frog Dog") is at
 * the top and row a ("Slime") at the bottom.  The 220x32 localized sprite is
 * centred in the authored 224x32 cell; the first cell is inset 18 px into the
 * 100 px-wide layout. */
#define CLEAR_ROW_TOP 364.0f
#define CLEAR_ROW_STEP 41.0f

static float clear_row_center_x(float gt)
{
    float layout_x = 480.0f + 538.45f + (245.0f - 538.45f) * gt;
    return layout_x - 50.0f + 18.0f + 112.0f;
}

static void draw_clear_rows(void)
{
    /* Stage 3 has eight entries whose threshold is 3.  Keep the authored
     * three-row baseline anchored where PC puts it, and grow the list upward
     * so the last three rows stay above the prompt. */
    int count = (G.clear_stage == 3) ? 8 : 3;
    float top = CLEAR_ROW_TOP - (float)(count - 3) * CLEAR_ROW_STEP;
    float cx = clear_row_center_x(clear_clip01(G.time, 2.75f));
    /* Eight rows reach up into the bright doorway at the centre of the
     * result art.  A light darkening keeps the white labels readable there;
     * the authored three-row screens are unchanged. */
    if (count > 3) {
        gfx_rect(cx - 114.0f, top - 4.0f, 228.0f,
                 (float)count * CLEAR_ROW_STEP + 4.0f,
                 0, 0, 0, 150);
    }
    for (int i = 0; i < count; i++) {
        int row = count - 1 - i;   /* top row is the last indexed row */
        const PackTexture *s = &G.ui_clear_icon[G.clear_stage - 1][row];
        if (!G.ui_clear_icon_ok[G.clear_stage - 1][row] || !s->tex || s->w < 2)
            continue;
        float cy = top + (float)i * CLEAR_ROW_STEP;
        gfx_quad(s->tex, cx, cy, (float)s->w, (float)s->h,
                 0, 0, 0, 1, 1, 255, 255, 255, 255);
    }
}

/* PC StageClear (level10), driven by the Recorded timeline tracks:
 *   White       size 768x747 -> 0 over 2.16667 s (Mask on the BackWhite
 *               image clips its two children)
 *   StageClear  x -42 -> -65.5 and Image color alpha 0 -> 1 over 0.5 s
 *   うどんげ影   x 172.3 -> -65.5 over 1.08333 s
 *   Gallery     x 538.45 -> 245 over 2.75 s (VerticalLayoutGroup,
 *               220x32 localized labels in 224x32 cells)
 *   決定キー...  anchor x 457 -> 357 and TMP font alpha 0 -> 1 over 4 s;
 *               its English line ends right-aligned at x=958
 * The White object is 768x747 at localScale 4, so its screen rect is
 * 3072x2988 centred at (742,234); the children's .25 scale cancels the
 * parent's 4 and lands them at the canvas centre. */
static void draw_tile_fade_progress(int cover, float p, int white);

static void draw_clear(void)
{
    if (!G.ui_clear_ok) {
        draw_overlay("STAGE CLEAR", "X  CONTINUE");
        return;
    }
    draw_clear_background();
    draw_clear_prompt();
    /* ConfettiRain renderer sorting order 111. */
    draw_clear_sparkles();
    /* ClearOpenEffect renderers sort at 120, behind the GalleryLayout rows
     * (150): draw the burst before the rows.  The extracted prefab has three
     * authored particle systems at this point:
     *   root 43: 25/s for 0.3 s, lifetime 3..4 s, size 1.4..1.7,
     *            speed .2 to .5, unit sphere, atlas_big_blue frame 7, and the
     *            serialized 7-key alpha flash;
     *   BigGlow: 3 s glow material, additive, blue startColor
     *            .0/.007843/1 alpha .392, size 4 -> .314, alpha 0 -> 1 at
     *            50.15% -> 0;
     *   BigStar: 34.69/s for 0.3 s, lifetime 2..3 s, size 1 -> 0,
     *            white -> cyan -> purple, alpha held to 83.89% then faded.
     * The prefab's .12 hierarchy scale and the 540 px / 0.675 world camera
     * convert the authored sizes to 96 px per unit; the glow renderer's .5
     * viewport cap limits it to 270 px.  All blue particles use the already
     * resident save_effect_blue atlas (the byte-identical atlas_big_blue). */
    float fx_age = G.clear_fx_t;
    if (G.clear_fx_done && fx_age < 4.5f) {
        /* effectPostion is GallaryImage2's RectTransform, whose pivot is
         * x=.075: the instantiated burst uses the pivot, not the row's
         * visual centre. */
        float ex = clear_row_center_x(1.0f) -
                   (0.5f - 0.075f) * 224.0f;
        float ey = CLEAR_ROW_TOP + CLEAR_ROW_STEP;
        GLuint blue_atlas = G.ui_save_effect.tex;
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        if (blue_atlas) {
            /* Root emitter 43: eight particles (25/s over 0.3 s).  The
             * serialized ColorModule has a white->blue 2-key colour with the
             * authored 7-key alpha flash and size 1 until 86.12%, then .482. */
            static const float rt[2] = {37386.0f / 65535.0f, 1.0f};
            static const float rrgb[6] = {1.0f, 1.0f, 1.0f,
                                          0.0f, 0.007843138f, 1.0f};
            static const float rat[7] = {0.0f, 16567.0f / 65535.0f,
                                         17447.0f / 65535.0f,
                                         37386.0f / 65535.0f,
                                         38412.0f / 65535.0f,
                                         52193.0f / 65535.0f, 1.0f};
            static const float rav[7] = {1.0f, 0.0f, 0.9921569f, 0.0f,
                                         0.9921569f, 0.9921569f, 0.0f};
            for (int i = 0; i < 8; i++) {
                unsigned int key = 0x434c454fu + (unsigned int)i * 0x9e3779b9u;
                float birth = (float)i / 25.0f;
                float age = fx_age - birth;
                if (age < 0.0f) continue;
                float life = 3.0f + clear_sparkle_rand(key + 1u);
                if (age >= life) continue;
                float u = age / life;
                float rad = 96.0f * sqrtf(clear_sparkle_rand(key + 2u));
                float dir = 2.0f * (float)M_PI * clear_sparkle_rand(key + 3u);
                float speed = 0.2f + 0.3f * clear_sparkle_rand(key + 4u);
                float px = ex + cosf(dir) * (rad + speed * 96.0f * age);
                float py = ey + sinf(dir) * (rad + speed * 96.0f * age);
                float sz = 96.0f * (1.4f + 0.3f * clear_sparkle_rand(key + 5u));
                if (u > 0.861244f)
                    sz *= 1.0f + (0.4824562f - 1.0f) *
                          ((u - 0.861244f) / (1.0f - 0.861244f));
                float r, g, b;
                gradient_rgb(rt, rrgb, 2, u, &r, &g, &b);
                float a = gradient_alpha(rat, rav, 7, u);
                gfx_quad(blue_atlas, px, py, sz, sz, 0,
                         7.0f / 8.0f, 2.0f / 8.0f, 1.0f, 3.0f / 8.0f,
                         (unsigned char)(r * 255.0f + 0.5f),
                         (unsigned char)(g * 255.0f + 0.5f),
                         (unsigned char)(b * 255.0f + 0.5f),
                         (unsigned char)(a * 255.0f + 0.5f));
            }
        }
        if (G.ui_effect_glow.tex && fx_age < 3.0f) {
            float k = fx_age / 3.0f;
            float size = 384.0f * (1.0f + (0.3140496f - 1.0f) * k);
            if (size > 270.0f) size = 270.0f;
            float ga = (k < 0.5015f) ? (k / 0.5015f) :
                       ((1.0f - k) / (1.0f - 0.5015f));
            if (ga < 0.0f) ga = 0.0f;
            if (ga > 1.0f) ga = 1.0f;
            unsigned char a = (unsigned char)(100.0f * ga + 0.5f);
            gfx_quad(G.ui_effect_glow.tex, ex, ey, size, size,
                     0, 0, 0, 1, 1, 0, 2, 255, a);
        }
        if (blue_atlas) {
            static const float st[3] = {12169.0f / 65535.0f,
                                        33867.0f / 65535.0f,
                                        64216.0f / 65535.0f};
            static const float srgb[9] = {1.0f, 1.0f, 1.0f,
                                          0.0f, 1.0f, 1.0f,
                                          0.07450981f, 0.0f, 1.0f};
            static const float sat[3] = {0.0f, 54979.0f / 65535.0f, 1.0f};
            static const float sav[3] = {1.0f, 1.0f, 0.0f};
            for (int i = 0; i < 11; i++) {
                unsigned int key = 0x51ed270bu * (unsigned int)i + 0xb16b00b5u;
                float birth = (float)i / 34.69f;
                float age = fx_age - birth;
                if (age < 0.0f) continue;
                float life = 2.0f + clear_sparkle_rand(key + 1u);
                if (age >= life) continue;
                float u = age / life;
                float dir = 2.0f * (float)M_PI * clear_sparkle_rand(key + 2u);
                /* Shape is a 0.75-radius sphere under the prefab's .12
                 * hierarchy scale; start speed is 1 (both scale to the
                 * 800 px/world canvas).  Pick a point inside the sphere, not
                 * a fixed ring. */
                float rad = 72.0f * sqrtf(clear_sparkle_rand(key + 3u));
                float px = ex + cosf(dir) * (rad + 96.0f * age);
                float py = ey + sinf(dir) * (rad + 96.0f * age);
                float sz = 96.0f;
                if (u > 0.6884058f)
                    sz *= (1.0f - u) / (1.0f - 0.6884058f);
                int frame = (int)(u * 8.0f);
                if (frame < 0) frame = 0;
                if (frame > 7) frame = 7;
                float r, g, b;
                gradient_rgb(st, srgb, 3, u, &r, &g, &b);
                float a = gradient_alpha(sat, sav, 3, u);
                gfx_quad(blue_atlas, px, py, sz, sz, 0,
                         (float)frame / 8.0f, 2.0f / 8.0f,
                         (float)(frame + 1) / 8.0f, 3.0f / 8.0f,
                         (unsigned char)(r * 255.0f + 0.5f),
                         (unsigned char)(g * 255.0f + 0.5f),
                         (unsigned char)(b * 255.0f + 0.5f),
                         (unsigned char)(a * 255.0f + 0.5f));
            }
        }
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    draw_clear_rows();
    draw_clear_actors();

    float fade = clear_clip01(G.time, 2.1666667f);
    float sw = 768.0f * (1.0f - fade) * 4.0f;
    float sh = 747.0f * (1.0f - fade) * 4.0f;
    if (sw > 0.05f && sh > 0.05f) {
        float scx = 480.0f + 262.0f;
        float scy = 270.0f - 36.0f;
        gfx_scissor(scx - sw * 0.5f, scy - sh * 0.5f, sw, sh);
        /* White's BackWhite Image is the Mask graphic. */
        gfx_quad(G.ui_clear_white.tex, scx, scy, sw, sh,
                 0, 0, 0, 1, 1, 255, 255, 255, 255);

        /* White's centre is screen (742,234).  Its children sit at local
         * y=-9 with White's scale 4, so StageClear and うどんげ影 are centred
         * at screen y=270, not 234: their 540-high canvas starts at y=0. */
        float shadow_t = clear_clip01(G.time, 1.0833333f);
        float shadow_x = 742.0f + (172.3f + (-65.5f - 172.3f) * shadow_t) * 4.0f;
        gfx_masked_quad(G.ui_clear_white.tex, G.ui_clear_shadow.tex,
                        shadow_x - VIEW_W * 0.5f, 0.0f,
                        VIEW_W, VIEW_H,
                        scx - sw * 0.5f, scy - sh * 0.5f, sw, sh,
                        255, 255, 255, 255);

        float title_t = clear_clip01(G.time, 0.5f);
        float title_x = 742.0f + (-42.0f + (-65.5f + 42.0f) * title_t) * 4.0f;
        unsigned char title_a = (unsigned char)(title_t * 255.0f);
        gfx_masked_quad(G.ui_clear_white.tex, G.ui_clear_rays.tex,
                        title_x - VIEW_W * 0.5f, 0.0f,
                        VIEW_W, VIEW_H,
                        scx - sw * 0.5f, scy - sh * 0.5f, sw, sh,
                        255, 255, 255, title_a);
        gfx_scissor_reset();
    }

    /* StageClearSceneBase.In FadeOut(0.3) uses the same TileFade mask as
     * every other scene transition, not a flat black alpha. */
    if (G.clear_reveal_t > 0.0f) {
        float p = 1.0f - G.clear_reveal_t / 0.3f;
        draw_tile_fade_progress(0, p, 0);
    }
}

static void draw_ending(void)
{
    gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
    int page = G.ending_page < 4 ? G.ending_page : 3;
    if (G.ui_ed_ok[page]) {
        unsigned char a = (unsigned char)(fminf(1.0f, G.ending_t / 1.0f) * 255.0f);
        draw_ui_540(&G.ui_ed_page[page], a);
    } else {
        draw_pc_center("THE END", 220, 2.5f, 255, 240, 200, 255);
    }
    int ti = 2 + page;
    int shown = oped_typewriter(G.ending_t, GALLERY_OPED_CURSOR_N[ti]);
    if (G.ui_oped_text_ok[ti] && G.ui_oped_text[ti].tex) {
        draw_oped_baked(ti, shown);
    } else {
        const char *text = G.ending_page < 3 ? G.ed_text[G.ending_page] : "";
        size_t n = strlen(text);
        if (shown > (int)n) shown = (int)n;
        draw_pc_wrapped_lh(text, shown, 41.0f, 44.0f, 0.73f, 883.0f, 19.0f,
                           255, 255, 255, 255);
    }
    draw_oped_next_prompt(G.ending_t);
}

static void draw_fit_tex(const PackTexture *t, float cx, float cy,
                         float maxw, float maxh)
{
    if (!t->tex) return;
    float fit = fminf(maxw / t->w, maxh / t->h);
    gfx_quad(t->tex, cx, cy, t->w * fit, t->h * fit,
             0, 0, 0, 1, 1, 255, 255, 255, 255);
}

static void draw_gallery_png_a(const PackTexture *t, float left, float top,
                               unsigned char a)
{
    if (!t->tex) return;
    left = floorf(left);
    top = floorf(top);
    gfx_quad(t->tex, left + (float)t->w * 0.5f, top + (float)t->h * 0.5f,
             (float)t->w, (float)t->h, 0, 0, 0, 1, 1,
             255, 255, 255, a);
}

static void draw_gallery_png(const PackTexture *t, float left, float top)
{
    draw_gallery_png_a(t, left, top, 255);
}

/* The authored gallery_room.png is 259x39: "Gallery" occupies alpha columns
 * 0..149, the row gap is 150..175, and "Room" starts at x=176.  The requested
 * top caption keeps only "Gallery", so sample the first 150 source columns
 * instead of editing the original PC asset. */
#define GALLERY_ROOM_TITLE_W 150.0f
static void draw_gallery_room_title(void)
{
    const PackTexture *t = &G.ui_gallery_room;
    if (!t->tex) return;
    float w = GALLERY_ROOM_TITLE_W;
    if (w > (float)t->w) w = (float)t->w;
    gfx_quad(t->tex, 20.0f + w * 0.5f, 19.0f + (float)t->h * 0.5f,
             w, (float)t->h, 0, 0, 0, w / (float)t->w, 1,
             255, 255, 255, 255);
}

static int gallery_motion_label_index(const char *label)
{
    for (int i = 0; i < GALLERY_MOTION_LABEL_COUNT; i++)
        if (strcmp(label, GALLERY_MOTION_LABEL_TEXT[i]) == 0) return i;
    return -1;
}

/* Image.m_Type == 1 (Sliced) on GalWatchSelectBtn.  Its UISprite has a
 * 10 px border at 200 PPU, which is 5 screen pixels on the 100 PPU canvas.
 * Stretching the 32x32 atlas turned the row ends into ellipses; draw the
 * nine authored slices instead. */
static void draw_gallery_white_button(float left, float top, float w, float h,
                                      unsigned char r, unsigned char g,
                                      unsigned char b, unsigned char a)
{
    const PackTexture *t = &G.ui_gallery_whitebtn;
    if (!t->tex) return;
    const float d = 5.0f;
    float u = 10.0f / (float)t->w;
    float v = 10.0f / (float)t->h;
    float x0 = left, x1 = left + d, x2 = left + w - d, x3 = left + w;
    float y0 = top, y1 = top + d, y2 = top + h - d, y3 = top + h;
    float xs[3] = {x1 - x0, x2 - x1, x3 - x2};
    float ys[3] = {y1 - y0, y2 - y1, y3 - y2};
    float xc[3] = {(x0 + x1) * 0.5f, (x1 + x2) * 0.5f, (x2 + x3) * 0.5f};
    float yc[3] = {(y0 + y1) * 0.5f, (y1 + y2) * 0.5f, (y2 + y3) * 0.5f};
    float us[4] = {0.0f, u, 1.0f - u, 1.0f};
    float vs[4] = {0.0f, v, 1.0f - v, 1.0f};
    for (int yy = 0; yy < 3; yy++) {
        for (int xx = 0; xx < 3; xx++) {
            gfx_quad(t->tex, xc[xx], yc[yy], xs[xx], ys[yy], 0,
                     us[xx], vs[yy], us[xx + 1], vs[yy + 1],
                     r, g, b, a);
        }
    }
}

/* Requested gallery footer: the PC cancel line moved to the bottom centre,
 * reduced to 90%, and its literal word Circle replaced by the approved
 * built-in Circle key glyph.  While a viewer frame is open, the square size
 * hint is added to its right.  This keeps the drawing area and the authored
 * Gallery Room header clear. */
static void draw_gallery_exit_hint(int show_size_hint)
{
    const char *a = "Press ";
    const char *b = " to exit.";
    const float s = 0.9f;
    const float icon = 8.0f * 1.8f;
    float aw = pc_text_width(a, s);
    float bw = pc_text_width(b, s);
    float total = aw + 6.0f + icon + 6.0f + bw;
    float x = floorf((VIEW_W - total) * 0.5f);
    /* The ViewWin's white lower rail ends at y=518; start below it so the
     * PC-font ink (18 px tall at 0.9 scale) never blends into the border. */
    float y = 520.0f;
    draw_pc_text(a, x, y, s, 255, 255, 255, 255);
    gfx_text(x + aw + 6.0f, y + 3.6f, GFX_GLYPH_CIRCLE, 1.8f,
             255, 255, 255, 255);
    draw_pc_text(b, x + aw + 6.0f + icon + 6.0f, y, s,
                 255, 255, 255, 255);
    if (show_size_hint) {
        /* The frame's size control, immediately right of the exit line.  Its
         * square uses the same one-pixel-lower baseline as the hub legend. */
        const char *c = "Change size with ";
        float cw = pc_text_width(c, s);
        float sx = x + total + 26.0f;
        draw_pc_text(c, sx, y, s, 255, 255, 255, 255);
        gfx_text(sx + cw + 6.0f, y + GLYPH_SQUARE_DY, GFX_GLYPH_SQUARE, 1.8f,
                 255, 255, 255, 255);
    }
}

static void draw_gallery_grid(void)
{
if (G.ui_gallery_bg.tex) draw_ui_full(&G.ui_gallery_bg, 255);
else gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);

draw_gallery_room_title();
draw_gallery_png(&G.ui_gallery_hdr_monsters, 22.0f, 97.0f);
draw_gallery_png(&G.ui_gallery_hdr_gameover, 22.0f, 215.0f);
draw_gallery_png(&G.ui_gallery_hdr_others, 22.0f, 418.0f);

/* BtnSelecter is the 96x96 yellow backing behind the selected 66x66
 * thumbnail.  It is a sibling below the buttons in level11, so draw it
 * first: the authored photo stays visible inside the glow. */
if (G.ui_gallery_select.tex && gallery_available(G.gallery_sel)) {
    float cx, cy;
    gallery_button_pos(G.gallery_sel, &cx, &cy);
    float left = floorf(cx - 48.0f);
    float top = floorf(cy - 48.0f);
    gfx_quad(G.ui_gallery_select.tex, left + 48.0f, top + 48.0f,
             96.0f, 96.0f, 0, 0, 0, 1, 1,
             255, 255, 255, 255);
}

for (int i = 0; i < GALLERY_COUNT; i++) {
    if (!gallery_available(i)) continue;
    float cx, cy;
    gallery_button_pos(i, &cx, &cy);
    float left = floorf(cx - 33.0f);
    float top = floorf(cy - 33.0f);
    /* MonsterBtn's own Image is SelectWin: a 66x66 white two-pixel
     * frame around a black core.  The photo in gallery_btn is the masked
     * child, so draw the authored frame underneath every tile. */
    if (G.ui_gallery_frame.tex) {
        unsigned char f = G.gallery_sel == i ? 245 : 255;
        gfx_quad(G.ui_gallery_frame.tex, left + 33.0f, top + 33.0f,
                 66.0f, 66.0f, 0, 0, 0, 1, 1, f, f, f, 255);
    }
    if (G.ui_gallery_btn_ok[i] && G.ui_gallery_btn[i].tex) {
        gfx_quad(G.ui_gallery_btn[i].tex, left + 33.0f, top + 33.0f,
                 66.0f, 66.0f, 0, 0, 0, 1, 1,
                 255, 255, 255, 255);
    } else {
        gfx_rect(left, top, 66, 66, 236, 236, 236, 255);
    }
}

}

/* PC level11's Gallery UI, drawn from the scene's authored pixels.  The grid
 * is the three prefab layout groups (Monsters 9, Game Over 10 + 3, Others 3);
 * selecting a thumbnail opens ViewWin with the exact motion list. */
static void draw_gallery(void)
{
    if (G.gallery_view) {
        if (G.gallery_kind == 3 || G.gallery_kind == 4) {
            gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
            const PackTexture *im = NULL;
            if (G.gallery_kind == 3) {
                int p = G.gallery_page < 2 ? G.gallery_page : 1;
                im = p == 0 ? &G.ui_story : &G.ui_story2;
            } else if (G.gallery_page < 4 && G.ui_ed_ok[G.gallery_page]) {
                im = &G.ui_ed_page[G.gallery_page];
            }
            if (im && im->tex) {
                unsigned char a = (unsigned char)(fmaxf(0.0f,
                    fminf(1.0f, gallery_oped_image_alpha())) * 255.0f);
                draw_ui_full(im, a);
            }
            /* OPEDText: 248,-129 in the 960x540 canvas, scale 0.73.  It is
             * plain white (no outline) and only appears once the 1 s image
             * hold has elapsed. */
            const char *txt = gallery_oped_text();
            int n = (int)strlen(txt);
            int shown = 0;
            if (G.gallery_oped_stage == 2) {
                shown = n; /* the old page stays up during its 0.5 s fade */
            } else if (G.gallery_oped_stage == 1 && G.gallery_oped_t >= 1.0f) {
                shown = G.gallery_oped_all ? n :
                        1 + (int)((G.gallery_oped_t - 1.0f) / 0.05f);
                if (shown > n) shown = n;
            }
            if (G.gallery_oped_stage == 2) shown = 0; /* SettingView clears it */
            int ti = G.gallery_kind == 3 ? G.gallery_page : 2 + G.gallery_page;
            if (shown > 0 && ti >= 0 && ti < 6 && G.ui_oped_text_ok[ti] &&
                G.ui_oped_text[ti].tex) {
                if (shown > GALLERY_OPED_CURSOR_N[ti])
                    shown = GALLERY_OPED_CURSOR_N[ti];
                if (shown > 0) {
                    const OpedCursor *cur = GALLERY_OPED_CURSORS[ti];
                    int line = cur[shown - 1].line;
                    int cx = cur[shown - 1].x;
                    const PackTexture *im = &G.ui_oped_text[ti];
                    /* Completed visual lines are fully revealed; only the
                     * current line is clipped at the typewriter cursor. */
                    if (line > 0) {
                        gfx_scissor(OPED_TEXT_X, OPED_TEXT_Y,
                                    OPED_TEXT_W, line * OPED_LINE_H);
                        gfx_quad(im->tex, OPED_TEXT_X + im->w * 0.5f,
                                 OPED_TEXT_Y + im->h * 0.5f,
                                 (float)im->w, (float)im->h,
                                 0, 0, 0, 1, 1, 255, 255, 255, 255);
                        gfx_scissor_reset();
                    }
                    if (cx > 0) {
                        if (cx > OPED_TEXT_W) cx = OPED_TEXT_W;
                        gfx_scissor(OPED_TEXT_X, OPED_TEXT_Y + line * OPED_LINE_H,
                                    cx, OPED_LINE_H);
                        gfx_quad(im->tex, OPED_TEXT_X + im->w * 0.5f,
                                 OPED_TEXT_Y + im->h * 0.5f,
                                 (float)im->w, (float)im->h,
                                 0, 0, 0, 1, 1, 255, 255, 255, 255);
                        gfx_scissor_reset();
                    }
                }
            } else if (shown > 0) {
                /* Data-folder fallback when the baked OP/ED page is absent. */
                draw_pc_wrapped_ex(txt, shown, 41.0f, 44.0f, 0.73f, 880.0f, 0,
                                   255, 255, 255, 255);
            }
            return;
        }

        /* WatchingPhaseView sits over the still-visible select view while its
         * CanvasGroup fades in over 0.25 s.  Draw the grid underneath and
         * ramp the whole ViewWin overlay, exactly like the authored hierarchy. */
        draw_gallery_grid();
        unsigned char ga = (unsigned char)(fminf(1.0f,
            G.gallery_view_t / GALLERY_VIEW_FADE) * 255.0f);
        /* ViewWin: the authored 960x540 window, not a custom frame. */
        if (G.ui_gallery_view_bg.tex)
            draw_ui_full(&G.ui_gallery_view_bg, ga);
        else
            gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, ga);
        {
            /* Centre the square + Select Motion title between the screen top
             * and the first button instead of letting it sit on that button. */
            float title_y = floorf((GALLERY_MOTION_TOP -
                                    (float)G.ui_gallery_motion_title.h) * 0.5f);
            draw_gallery_png_a(&G.ui_gallery_motion_title, 19.0f, title_y, ga);
        }

        const GalleryEntry *entry = gallery_entry_for(G.gallery_sel);
        if (entry) {
            /* GalWatchSelectBtn's SelectedColor is (1, .9729, 0), not the
             * white Button palette: focus tints the button yellow. */
            const unsigned char sr = 255;
            const unsigned char sg = 248;
            const unsigned char sb = 0;
            int can_play_all = gallery_play_all_available(G.gallery_sel);
            int max_scroll = gallery_scroll_max(entry, can_play_all);
            int scroll = G.gallery_scroll;
            if (scroll < 0) scroll = 0;
            if (scroll > max_scroll) scroll = max_scroll;
            for (int i = 0; i < entry->count; i++) {
                int row = i - scroll;
                if (row < 0 || row >= GALLERY_LIST_SLOTS) continue;
                float top = floorf(GALLERY_MOTION_TOP +
                                   (float)row * (GALLERY_ROW_H + GALLERY_ROW_GAP));
                int focus = (i == G.gallery_motion &&
                             !G.gallery_all_focus);
                draw_gallery_white_button(31.0f, top, 229.55f, GALLERY_ROW_H,
                                          sr, focus ? sg : 255,
                                          focus ? sb : 255, ga);
                int li = gallery_motion_label_index(entry->motions[i].label);
                if (li >= 0) {
                    const PackTexture *lt = &G.ui_gallery_motion_label[li];
                    if (G.ui_gallery_motion_label_ok[li] && lt->tex) {
                        /* TMP margin (-14.6, -8.4) plus right -27.17 and
                         * bottom 16.70 puts the 18 px line at the button
                         * centre; the baked ink is centred on that line. */
                        gfx_quad(lt->tex, 145.21f, top + 18.16f,
                                 (float)lt->w, (float)lt->h, 0,
                                 0, 0, 1, 1, 0, 0, 0, ga);
                        continue;
                    }
                }
                float tw = 7.5f * (float)strlen(entry->motions[i].label);
                draw_pc_text(entry->motions[i].label,
                             31.0f + (229.55f - tw) * 0.5f,
                             top + 9.0f, 0.75f, 0, 0, 0, ga);
            }

            /* Play All is the same width/height as a Select Motion row and
             * is the last slot in the scrolling list. */
            int all_row = entry->count - scroll;
            if (can_play_all && all_row >= 0 && all_row < GALLERY_LIST_SLOTS) {
                float all_top = floorf(GALLERY_MOTION_TOP +
                    (float)all_row * (GALLERY_ROW_H + GALLERY_ROW_GAP));
                int all_focus = G.gallery_all_focus || G.gallery_play_all;
                draw_gallery_white_button(31.0f, all_top, 229.55f, GALLERY_ROW_H, sr,
                                          all_focus ? sg : 255,
                                          all_focus ? sb : 255, ga);
                /* PC-font label plus the built-in PlayStation triangle cell
                 * (the '~' glyph), right after "All".  Scale 1.0 matches the
                 * 18 px ink of the baked Select Motion labels.  The triangle
                 * uses an integer 2x scale: 1.8x rounds the two 45-degree
                 * sides to different widths, so the right slope looked thin. */
                const char *label = "Play All";
                float tw = 10.0f * (float)strlen(label);
                float tri = 7.0f * 2.0f;
                float tx = 31.0f + (229.55f - (tw + 6.0f + tri)) * 0.5f;
                draw_pc_text(label, tx, all_top + 6.0f, 1.0f, 0, 0, 0, ga);
                gfx_text(floorf(tx + tw + 6.0f), floorf(all_top + 10.0f),
                         "~", 2.0f,
                         0, 0, 0, ga);
            }

            /* Thin white scroll bar for the 13-row fake-Udonge list.  Its
             * 464 px track stays inside the ViewWin's 492 px interior. */
            int content = entry->count + (can_play_all ? 1 : 0);
            if (content > GALLERY_LIST_SLOTS) {
                float track_h = GALLERY_SCROLL_H;
                float thumb_h = track_h * (float)GALLERY_LIST_SLOTS /
                                (float)content;
                if (thumb_h < 24.0f) thumb_h = 24.0f;
                float thumb_y = GALLERY_SCROLL_TOP;
                if (max_scroll > 0)
                    thumb_y += (float)scroll / (float)max_scroll *
                               (track_h - thumb_h);
                gfx_rect(GALLERY_SCROLL_X, GALLERY_SCROLL_TOP,
                         GALLERY_SCROLL_W, track_h, 255, 255, 255, 70);
                gfx_rect(GALLERY_SCROLL_X, thumb_y, GALLERY_SCROLL_W,
                         thumb_h, 255, 255, 255, 235);
            }

            /* SizeX1Btn / SizeX2Btn are present for every PC gallery entry;
             * their serialized anchors (445.21,274)/(445.21,234.8) land at
             * screen (875.2,46)/(875.2,85.2). */
            /* SizeX1Btn / SizeX2Btn show the active size in the authored
             * SelectedColor; Square is the Vita shortcut for both. */
            draw_gallery_white_button(875.2f - 43.13f * 0.5f, 46.0f - 18.16f,
                                      43.13f, 36.32f, sr,
                                      G.gallery_scale == 100 ? sg : 255,
                                      G.gallery_scale == 100 ? sb : 255, ga);
            draw_gallery_white_button(875.2f - 43.13f * 0.5f,
                                      85.2f - 18.16f,
                                      43.13f, 36.32f, sr,
                                      G.gallery_scale == 200 ? sg : 255,
                                      G.gallery_scale == 200 ? sb : 255, ga);
            if (G.ui_gallery_x1.tex)
                gfx_quad(G.ui_gallery_x1.tex, 874.6f, 46.0f,
                         (float)G.ui_gallery_x1.w, (float)G.ui_gallery_x1.h,
                         0, 0, 0, 1, 1, 0, 0, 0, ga);
            if (G.ui_gallery_x2.tex)
                gfx_quad(G.ui_gallery_x2.tex, 874.6f, 85.2f,
                         (float)G.ui_gallery_x2.w, (float)G.ui_gallery_x2.h,
                         0, 0, 0, 1, 1, 0, 0, 0, ga);

            /* PC's animator is a SpriteRenderer (sortingOrder 16) over a
             * Canvas of order 0.  Tatie's close-up and Boss 2's x2 drawing
             * are taller than the ViewWin; clip those to the
             * authored interior and redraw the frame border in front so the
             * overhang is hidden instead of resized.  Every other entry keeps
             * its approved framing. */
            int clip_art = G.gallery_kind == 2 ||
                (G.gallery_scale == 200 &&
                 strcmp(entry->pack, "e12") == 0);
            const GalleryMotion *motion =
                &entry->motions[G.gallery_play_motion];
            const GalleryMotion *all_chain = NULL;
            const char *frame_clip = motion->clip;
            float frame_at = 0.0f;
            int tex = -1;
            float aw = 0, ah = 0;
            int have_frame;
            if (G.gallery_play_all && can_play_all) {
                have_frame = gallery_all_sample(G.gallery_sel, G.gallery_all_t,
                                                &all_chain, &frame_clip,
                                                &frame_at, &tex, &aw, &ah);
            } else {
                have_frame = gallery_motion_frame(motion, G.gallery_anim_t,
                                                  &frame_clip, &frame_at,
                                                  &tex, &aw, &ah);
            }
            if (have_frame && tex >= 0) {
                Stage *ast = gallery_actor_pack();
                float sc = G.gallery_scale == 200 ? 2.0f : 1.0f;
                /* Tatie's closeup is 513x637 native, taller than the 464 px
                 * ViewWin box.  Her x1 view restores the approved fit; x2 is
                 * intentionally native 2x and is clipped instead. */
                if (G.gallery_kind == 2 && G.gallery_scale != 200)
                    sc = gallery_actor_fit(frame_clip);
                float dw = floorf((float)ast->tex[tex].w * sc);
                float dh = floorf((float)ast->tex[tex].h * sc);
                float px, py;
                gallery_clip_pivot(frame_clip, &px, &py);
                float ty = (float)G.gallery_anim_y;
                float left = 601.0f - px * dw;
                float top = ty - (1.0f - py) * dh;
                if (clip_art)
                    gfx_scissor(GALLERY_VIEW_CLIP_X, GALLERY_VIEW_CLIP_Y,
                                GALLERY_VIEW_CLIP_W, GALLERY_VIEW_CLIP_H);
                /* SpriteRenderer, not a CanvasRenderer: WatchingPhaseView's
                 * CanvasGroup fade does not touch the animator in PC, so the
                 * artwork pops in at full alpha while the ViewWin and rows
                 * fade over 0.25 s. */
                gfx_quad(ast->tex[tex].tex, floorf(left) + dw * 0.5f,
                         floorf(top) + dh * 0.5f, dw, dh,
                         0, 0, 0, 1, 1, 255, 255, 255, 255);
                if (clip_art)
                    gfx_scissor_reset();
            } else if (G.ui_gallery_btn_ok[G.gallery_sel] &&
                       G.ui_gallery_btn[G.gallery_sel].tex) {
                /* Never leave the last-row Tatie entry as a black rectangle
                 * if an older installed data folder predates gallery/tatie.udp.
                 * The correct PC thumbnail remains visible and the normal clip
                 * data is used as soon as the pack is present. */
                float iw = (float)G.ui_gallery_btn[G.gallery_sel].w * 4.0f;
                float ih = (float)G.ui_gallery_btn[G.gallery_sel].h * 4.0f;
                if (clip_art)
                    gfx_scissor(GALLERY_VIEW_CLIP_X, GALLERY_VIEW_CLIP_Y,
                                GALLERY_VIEW_CLIP_W, GALLERY_VIEW_CLIP_H);
                gfx_quad(G.ui_gallery_btn[G.gallery_sel].tex, 601.0f,
                         (float)G.gallery_anim_y,
                         iw, ih, 0, 0, 0, 1, 1, 255, 255, 255, 255);
                if (clip_art)
                    gfx_scissor_reset();
            }

            /* The authored white frame is a separate layer in front of the
             * clipped drawing.  Redraw just its four border strips so the
             * frame edge stays clean over the art without covering the
             * interior or the motion list. */
            if (clip_art && G.ui_gallery_view_bg.tex) {
                gfx_scissor(284.0f, 18.0f, 6.0f, 504.0f);
                draw_ui_full(&G.ui_gallery_view_bg, ga);
                gfx_scissor_reset();
                gfx_scissor(899.0f, 18.0f, 6.0f, 504.0f);
                draw_ui_full(&G.ui_gallery_view_bg, ga);
                gfx_scissor_reset();
                gfx_scissor(284.0f, 18.0f, 621.0f, 7.0f);
                draw_ui_full(&G.ui_gallery_view_bg, ga);
                gfx_scissor_reset();
                gfx_scissor(284.0f, 515.0f, 621.0f, 7.0f);
                draw_ui_full(&G.ui_gallery_view_bg, ga);
                gfx_scissor_reset();
            }
        }
        draw_gallery_exit_hint(1);
        return;
    }

    draw_gallery_grid();
    draw_gallery_exit_hint(0);
}

static void draw_tile_fade_progress(int cover, float p, int white)
{
    if (p < 0.0f) p = 0.0f;
    if (p > 1.0f) p = 1.0f;
    /* UI/Fade Alpha: discard when mask.a - (2*Range - 1) < 0.001.  FadeImage
     * passes Range = 1 - cutoutRange, so a cover threshold falls 1 -> -1 and
     * a reveal threshold rises -1 -> 1. */
    float threshold = cover ? (1.0f - 2.0f * p) : (-1.0f + 2.0f * p);
    if (gfx_fade_ready()) {
        gfx_fade_draw(threshold, white);
        return;
    }
    for (int ty = 0; ty < 8; ty++) {
        for (int tx = 0; tx < 8; tx++) {
            float tile = (float)fade_tiles[ty][tx] / 255.0f;
            /* UI/Fade Alpha writes maskAlpha - threshold to output alpha, so
             * each cell fades in/out over its alpha range instead of popping
             * on at full opacity.  Cells stay square, exactly like the mask. */
            float alpha = tile - threshold;
            if (alpha > 1.0f) alpha = 1.0f;
            if (alpha >= 0.001f) {
                unsigned char c = white ? 255 : 0;
                gfx_rect(tx * 120.0f, ty * 67.5f, 120.0f, 67.5f,
                         c, c, c, (unsigned char)(alpha * 255.0f));
            }
        }
    }
}

static void draw_tile_fade(void)
{
    if (!G.fade_state) return;
    if (G.fade_state == 3) {
        unsigned char c = G.fade_white ? 255 : 0;
        gfx_rect(0, 0, VIEW_W, VIEW_H, c, c, c, 255);
        return;
    }
    float p = G.fade_dur > 0.0f ? G.fade_t / G.fade_dur : 1.0f;
    draw_tile_fade_progress(G.fade_state == 1, p, G.fade_white);
}

static void boot_load_rest(void)
{
    if (g_boot_loading_done) return;
    /* Nothing to load without game data.  The splash pool and its fade are
     * VPK-owned, so the launch sequence still plays; the popup follows it. */
    if (G.no_data) { g_boot_loading_done = 1; return; }
    if (!g_ui_assets_loaded) {
        load_ui_assets();
        g_ui_assets_loaded = 1;
    }
    load_actor_pack();
    audio_preload_bgm("0_Title");
    g_boot_loading_done = 1;
}

/* Our splash, then the developer's own Unity splash, then the title.
 * LiveArea pic0 is deliberately neutral so the app is the only owner of
 * these launch images.  Any action skips after a short guard. */
static void update_intro(const Input *in, float dt)
{
    G.intro_t += dt;
    int have_dev = G.ui_intro_dev.tex != 0;
    /* Our splash holds for the locked 2.4 s.  The developer card then holds
     * for the original 2.8 s; without a data-folder copy the launch sequence
     * ends with the 0.45 s fade to black instead. */
    float duration = G.intro_phase == 0 ? 2.4f :
                     (have_dev ? 2.8f : 0.45f);
    int skip = G.intro_t > 0.35f && (in->jump_pressed || in->back_pressed);
    if (G.intro_t >= duration || skip) {
        /* Do not start the blocking boot load during our 2.4 s splash.  Wait
         * until the developer card (or its fade) is established, so the splash
         * timer is not stretched by texture/BGM loading. */
        if (G.intro_phase == 1) boot_load_rest();
        G.intro_phase++;
        G.intro_t = 0.0f;
        if (G.intro_phase >= 2) {
            G.state = ST_TITLE;
            G.sel = 0;
            G.title_anim = 0.0f;
            title_music();
        }
    }
    if (G.intro_phase == 1 && !g_boot_loading_done && G.intro_t >= 0.45f)
        boot_load_rest();
}

/* VPK-only credit line for the developer's Unity card.  Keeping this as a
 * separate overlay leaves the approved intro cross-fade untouched and keeps
 * the raw Steam splash_original.png as the player installed it. */
static void draw_intro_credit(void)
{
    if (G.intro_phase != 1 || !G.ui_intro_dev.tex) return;
    if (!g_intro_credit_tried) {
        g_intro_credit_tried = 1;
        if (!pack_read("sce_sys/splash_port_credit.png",
                       &g_intro_credit, 0))
            g_intro_credit.tex = 0;
    }
    if (!g_intro_credit.tex) return;
    /* Hold the port credit with the card so the splash has one steady
     * brightness for its whole 2.8 s. */
    gfx_quad(g_intro_credit.tex, 478.0f, 430.0f + g_intro_credit.h * 0.5f,
             (float)g_intro_credit.w, (float)g_intro_credit.h,
             0, 0, 0, 1, 1, 255, 255, 255, 255);
}

static void draw_intro(void)
{
    gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
    if (!G.ui_intro_port.tex) return;
    if (G.intro_phase == 0) {
        gfx_quad(G.ui_intro_port.tex, VIEW_W * 0.5f, VIEW_H * 0.5f,
                 VIEW_W, VIEW_H, 0, 0, 0, 1, 1, 255, 255, 255, 255);
    } else if (G.ui_intro_dev.tex) {
        /* The developer card is a static PC reference.  Hold it at full
         * brightness for the whole 2.8 s; the old 0.45 s cross-fade in and
         * out made the card visibly change brightness on the physical Vita. */
        gfx_quad(G.ui_intro_dev.tex, VIEW_W * 0.5f, VIEW_H * 0.5f,
                 VIEW_W, VIEW_H, 0, 0, 0, 1, 1, 255, 255, 255, 255);
    } else {
        /* Fade our splash to black; the title's own fade-in follows. */
        float a = 1.0f - G.intro_t / 0.45f;
        if (a < 0.0f) a = 0.0f;
        if (a > 1.0f) a = 1.0f;
        gfx_quad(G.ui_intro_port.tex, VIEW_W * 0.5f, VIEW_H * 0.5f,
                 VIEW_W, VIEW_H, 0, 0, 0, 1, 1, 255, 255, 255,
                 (unsigned char)(a * 255.0f));
    }
}

/* PC 2D lighting for the cave stages.  Their scenes (level3..level8) set
 * Global Light 2D intensity 0.0, so brightness is exactly the player's
 * Point Light 2D: white, intensity 1.0, localPosition (-0.04, 0.58),
 * falloffIntensity 0.5, which URP's falloff lookup resolves to a linear
 * ramp between the authored inner and outer radii.  Drawing 1 - light as
 * black vertex alpha before the HUD multiplies the world exactly as the
 * sprite lit shader would.  Stage 1, Stage 3 and the bosses use that exact
 * full-strength result.
 *
 * Stage 2 uses full strength and combines the player's light with the 86
 * authored 0.33-unit map lights in one light map (see gfx_lightmap_*), so the
 * bulbs light their authored art and the floor around them exactly like PC.
 * The in-world red-slime capture and pause screen use the same pass. */
#define STAGE2_LIGHT_STRENGTH 1.0f
static void draw_cave_light(void)
{
    /* Each cave scene contains two authored Player objects: the playable one
     * at the stage start (its point light has the unique radii used here) and
     * a parked duplicate at (6840, 4691) whose light is 1.7447/4.5554.  Only
     * the start-position player's light is active in play; counting the
     * parked copy would over-brighten the 174-455 px ring.
     * Index order follows STAGE_IDS: stage1, stage2, stage3, boss1, boss2,
     * boss3 -> PC level3, level5, level7, level4, level6, level8. */
    static const float inner[6] = {2.1915f, 1.7447f, 1.88f,
                                   2.4078f, 1.7447f, 1.7447f};
    static const float outer[6] = {9.5456f, 4.5554f, 9.9008f,
                                   6.2311f, 6.3838f, 6.1336f};
    if (G.stage_index < 0 || G.stage_index >= 6) return;
    float strength = (G.stage_index == 1) ? STAGE2_LIGHT_STRENGTH : 1.0f;
    /* RedFlashGimmick drives its white player Light2D to 1 - EffectValue.
     * Stage 3's fake boss uses the 0.15 chage pulse and the 1.0 attack
     * flash; Stage 3Boss uses the same 1.0 attack flash. */
    float redflash = 0.0f;
    if (G.stage_index == 2) redflash = G.redflash_pulse;
    if (G.flash_on) {
        float f = redflash_effect_at(G.flash_t);
        if (f > redflash) redflash = f;
    }
    if (G.fake_flash_on) {
        float f = redflash_effect_at(G.fake_flash_t);
        if (f > redflash) redflash = f;
    }
    if (G.stage_index == 2 || G.stage_index == 5)
        strength *= 1.0f - redflash;
    /* G.py is the body centre; the player root (where the light lives) is
     * PL_HH below it, so the authored +0.578 becomes +0.158 here. */
    float lx = G.px - 0.043f;
    float ly = G.py - PL_HH + 0.578f;
    if ((G.stage_index == 4 || G.stage_index == 5) && G.boss_state > 0) {
        /* Stage2Boss.In and Stage3Boss's trigger detach the player light and
         * DOMove it to bossCameraTgt over 1.5 s (OutQuad).  It stays there for
         * the whole fight, then is reparented to the player and DOLocalMove(0,
         * 1.5 s) brings it back to her root.  Stage 2 waits 4.4 s after death;
         * Stage 3 returns it at the 1.5 s BossEndEffect. */
        const float bx = G.boss_camx;
        const float by = G.boss_camy;
        const float death_light_t = (G.stage_index == 4) ? 4.4f : 1.5f;
        if ((G.boss_state == 1 || G.boss_state == 2) &&
            G.boss_light_t < 1.5f) {
            float u = G.boss_light_t / 1.5f;
            float k = 1.0f - (1.0f - u) * (1.0f - u);
            lx = G.boss_light_x0 + (bx - G.boss_light_x0) * k;
            ly = G.boss_light_y0 + (by - G.boss_light_y0) * k;
        } else if (!(G.boss_state == 3 && G.boss_dead_t >= death_light_t)) {
            lx = bx;
            ly = by;
        } else {
            float u = (G.boss_dead_t - death_light_t) / 1.5f;
            if (u > 1.0f) u = 1.0f;
            float k = 1.0f - (1.0f - u) * (1.0f - u);
            lx = bx + (G.px - bx) * k;
            ly = by + (G.py - PL_HH - by) * k;
        }
    }
    if (G.stage_index == 3 && G.boss_state > 0) {
        /* Stage1Boss's trigger detaches the player light and DOMoves it to
         * boss1View.paths[0] over 1.5 s (OutQuad).  It stays at the boss's
         * spawn point for the whole fight, then at 4.4 s after death the light
         * is reparented to the player and DOLocalMove(0, 1.5 s). */
        const float bx = BOSS1_PATH[0][0];
        const float by = BOSS1_PATH[0][1];
        if (G.boss_state == 1 && G.boss_intro_t < 1.5f) {
            float u = G.boss_intro_t / 1.5f;
            float k = 1.0f - (1.0f - u) * (1.0f - u);
            lx += (bx - lx) * k;
            ly += (by - ly) * k;
        } else if (!(G.boss_state == 3 && G.boss_dead_t >= 4.4f)) {
            lx = bx;
            ly = by;
        } else {
            float u = (G.boss_dead_t - 4.4f) / 1.5f;
            if (u > 1.0f) u = 1.0f;
            float k = 1.0f - (1.0f - u) * (1.0f - u);
            /* DOLocalMove(Vector3.zero) leaves the light on the player root,
             * not at its original (+/-0.04, +0.578) local offset. */
            lx = bx + (G.px - bx) * k;
            ly = by + (G.py - PL_HH - by) * k;
        }
    }
    /* Stage 2 uses one combined light map: the player's point light plus the
     * 86 authored map lights, clamped like URP's 2D light texture, then the
     * whole world is multiplied by it once.  This gives the bulbs their
     * authored floor light and keeps the far cave identical to PC. */
    if ((G.stage_index == 1 || G.stage_index == 4) &&
        gfx_lightmap_begin()) {
        gfx_lightmap_circle(sx_of(lx), sy_of(ly),
                            inner[G.stage_index] * PPU,
                            outer[G.stage_index] * PPU, strength);
        if (G.stage_index == 1) {
            for (int i = 0; i < STAGE2_LIGHT_COUNT; i++)
                gfx_lightmap_dot(sx_of(STAGE2_LIGHTS[i][0]),
                                 sy_of(STAGE2_LIGHTS[i][1]));
        }
        gfx_lightmap_end();
        return;
    }
    static int lightmap_fail_logged;
    if (G.stage_index == 1 && !lightmap_fail_logged) {
        lightmap_fail_logged = 1;
        dbg_log("stage2 lightmap unavailable; player light only");
    }
    gfx_cave_light(sx_of(lx), sy_of(ly),
                   inner[G.stage_index] * PPU, outer[G.stage_index] * PPU,
                   strength);
}

/* In-world State_Pl_RedSlime_*: draw the world as it was and put the current
 * red_H phase at the player's feet, at the authored 100 ppu (237x231), i.e.
 * the same native scale as every other actor.  Textures are uploaded per
 * phase, so the engulf never needs the 12 MiB full sheet set at once. */
static void draw_red_h_world(void)
{
    draw_stage();
    draw_web_barriers();   /* PC Character 0, before every actor */
    draw_save_flags();
    draw_props();
    draw_breakables();
    /* Keep ordinary actors under the authored foreground, as in ST_PLAY.
     * The red-H pair is the only drawing that goes above it; the shared veil
     * then blends the foreground back over the pair's lower lip. */
    draw_enemies();
    draw_red_flash();
    /* PC Bullet is sorting layer 3, above Character 2 and below Ground_Top 4.
     * This pass used to run before draw_enemies(), so a WhiteMon shot during
     * a red-slime capture appeared behind the monster. */
    draw_bullets();
    draw_stage_foreground();
    float pair_bottom = 0.0f, pair_dh = 2.37f;
    int have_pair = 0;
    /* The engulf replaces the player's renderer, so it belongs in her draw
     * slot (after enemies, before bullets/effects/light). */
    if (!G.h_break) {
        const char *clip;
        float at;
        red_h_clip_at(&clip, &at);
        if (strcmp(g_red_h_world_clip, clip) != 0) {
            if (g_red_h_world_clip[0])
                pack_release_clip_textures(&g_player_anim, g_red_h_world_clip,
                                           NULL);
            int n = pack_reload_clip_textures(&g_player_anim, clip, NULL);
            snprintf(g_red_h_world_clip, sizeof(g_red_h_world_clip), "%s",
                     clip);
            npc_diag("h8 in-world %s uploaded %d sheets", clip, n);
        }
        int tex = -1;
        float aw = 0, ah = 0;
        Stage *pstage = NULL;
        if (player_frame(clip, at, &tex, &aw, &ah, &pstage) &&
            pstage && tex >= 0) {
            /* red_H is authored on the player pivot (0.5, 0.1): the drawing's
             * centre sits 0.4 * height above her feet. */
            float cx = sx_of(G.px);
            float cy = sy_of(G.py - PL_HH + ah * 0.4f);
            float dh = floorf(ah * PPU);
            gfx_quad(pstage->tex[tex].tex, floorf(cx), floorf(cy),
                     floorf(aw * PPU), dh, 0, 0, 0, 1, 1,
                     255, 255, 255, 255);
            pair_bottom = floorf(cy) + dh * 0.5f;
            pair_dh = dh / PPU;
            have_pair = 1;
        }
    }
    if (have_pair) {
        draw_capture_foreground_veil(pair_bottom, pair_dh);
    } else {
        /* No pair drawing (the loss fade): keep the old opaque foreground
         * over the remaining world instead of leaving enemies above it. */
        draw_stage_foreground();
    }
    draw_save_effects();
    draw_effects();
    draw_damage_numbers();
    draw_cave_light();
}

void game_draw(void)
{
    /* A stage upload frees the ui/effect_* sheets; put them back on the first
     * frame that would draw them (no-op while they are resident). */
    ui_effects_ensure();
    /* Always clear the framebuffer.  This used to be the unbraced body of
     * an if that only matched gameplay states, so title and StageClear kept
     * the previous frames: the sliding logo/silhouette left ghost trails. */
    gfx_frame_begin();
#if UDONGE_PREVIEW == 109
    /* Boss 2 escape trace, logged from draw so it keeps running after the H. */
    {
        static int p109_seen, p109_tick, p109_next;
        if (G.h_active) p109_seen = 1;
        if (p109_seen && !G.h_active) {
            int bi = -1;
            for (int i = 0; i < G.nenemies; i++)
                if (G.enemies[i].id == 12) { bi = i; break; }
            if (bi >= 0) {
                Enemy *e = &G.enemies[bi];
                if (p109_tick == p109_next) {
                    float at = 0.0f;
                    const char *clip = enemy_anim_clip(e, &at);
                    int tex = -1, ok = 0;
                    float aw = 0, ah = 0;
                    if (clip && clip[0])
                        ok = enemy_frame(e, clip, at, &tex, &aw, &ah);
                    float ex = sx_of(e->x), ey = sy_of(e->y);
                    int on_screen = ex > -240.0f && ex < VIEW_W + 240.0f &&
                                    ey > -320.0f && ey < VIEW_H + 260.0f;
                    int bosses = 0, wall = 0;
                    for (int i = 0; i < G.nenemies; i++)
                        if (G.enemies[i].id == 12 && G.enemies[i].active)
                            bosses++;
                    for (int i = 0; i < G.nprops; i++)
                        if (G.props[i].type == 8 && G.props[i].active) wall = 1;
                    npc_diag("p109 t=%.2f bosses=%d wall=%d state=%d boss=%d alive=%d dead_t=%.2f"
                             " h=%d world=%d hen=%d"
                             " e[a=%d d=%d hp=%d/%d ai=%d ait=%.2f"
                             " pos=%.2f,%.2f on=%d dir=%d mv=%d wf=%d]"
                             " clip=%s ok=%d art=%.2fx%.2f scr=%.1f,%.1f vis=%d"
                             " p=%.2f,%.2f cam=%.2f,%.2f",
                             (double)G.time, bosses, wall, G.state, G.boss_state,
                             G.boss_alive, (double)G.boss_dead_t,
                             G.h_active, G.h_world, G.h_enemy,
                             e->active, e->dead, e->hp, e->maxhp,
                             e->ai_state, (double)e->ai_t, (double)e->x,
                             (double)e->y, e->on_ground, e->dir,
                             e->move_phase, e->wait_frames,
                             clip ? clip : "-", ok, (double)aw, (double)ah,
                             (double)ex, (double)ey, on_screen,
                             (double)G.px, (double)G.py,
                             (double)G.camx, (double)G.camy);
                    p109_next += (p109_tick < 60) ? 1 :
                                 (p109_tick < 180) ? 30 : 60;
                }
                p109_tick++;
            } else {
                if (p109_tick == p109_next) {
                    int wall = 0;
                    for (int i = 0; i < G.nprops; i++)
                        if (G.props[i].type == 8 && G.props[i].active) wall = 1;
                    npc_diag("p109 lost t=%.2f n=%d loaded=%d state=%d boss=%d"
                             " alive=%d dead_t=%.2f props=%d wall=%d h=%d",
                             (double)G.time, G.nenemies, G.loaded, G.state,
                             G.boss_state, G.boss_alive, (double)G.boss_dead_t,
                             G.nprops, wall, G.h_active);
                    for (int s = 0; s < G.nenemies && s < 4; s++)
                        npc_diag("p109 slot%d id=%d a=%d d=%d hp=%d pos=%.2f,%.2f",
                                 s, G.enemies[s].id, G.enemies[s].active,
                                 G.enemies[s].dead, G.enemies[s].hp,
                                 (double)G.enemies[s].x, (double)G.enemies[s].y);
                    p109_next += 60;
                }
                p109_tick++;
            }
        }
    }
#endif
#if UDONGE_PREVIEW == 55 || UDONGE_PREVIEW == 56 || UDONGE_PREVIEW == 57 || UDONGE_PREVIEW == 58 || UDONGE_PREVIEW == 59
    /* Capture-sequence trace, logged from the draw path so it keeps running
     * after update_play() hands over to ST_H / ST_GAMEOVER. */
    {
        static int tick, last_key = -1, go_logged;
        tick++;
        int key = G.state * 100 + (G.h_active ? 10 : 0) +
                  (G.h_break ? 1 : 0);
        if ((tick % 20 == 0) || (key != last_key)) {
            last_key = key;
            Enemy *ce = (G.h_enemy >= 0 && G.h_enemy < G.nenemies)
                            ? &G.enemies[G.h_enemy] : NULL;
            int ptex = -1;
            float paw = 0, pah = 0, pat = 0;
            const char *pclip = (ce && G.h_active) ?
                                 enemy_anim_clip(ce, &pat) : "";
            int pok = ce && pclip[0] &&
                      enemy_frame(ce, pclip, pat, &ptex, &paw, &pah);
            int rtex = -1;
            float rw = 0, rh = 0;
            int rok = (G.h_active && !G.h_world) ?
                      player_frame("pl/red_H0", G.h_t, &rtex, &rw, &rh, NULL) : 0;
            npc_diag("pvc redh ok=%d tex=%d %.2fx%.2f", rok, rtex,
                     (double)rw, (double)rh);
            if (G.h_active && G.h_world && G.h_enemy >= 0 &&
                G.h_enemy < G.nenemies) {
                Enemy *ce = &G.enemies[G.h_enemy];
                float ccx = 0, ccy = 0;
                capture_camera_offset(ce->id, ce->dir, &ccx, &ccy);
                float ggx = 0, ggy = 0;
                capture_gauge_offset(ce->id, ce->dir, &ggx, &ggy);
                npc_diag("pvc cam e=%.3f,%.3f dir=%d target=%.3f,%.3f"
                         " gauge=%.3f,%.3f zoom=%.2f", (double)ce->x,
                         (double)ce->y, ce->dir, (double)(ce->x + ccx),
                         (double)(ce->y + ccy), (double)(ce->x + ggx),
                         (double)(ce->y + ggy),
                         (double)(1.0f + (G.h_zoom_t >= 0.5f ? 1.0f :
                                          G.h_zoom_t / 0.5f)));
            }
            npc_diag("pvc t=%.2f state=%d active=%d world=%d id=%d h_t=%.2f"
                     " phase=%d break=%d anim=%.2f go_t=%.2f clip=%s ok=%d"
                     " art=%.2fx%.2f scale=%.2f",
                     (double)G.time, G.state, G.h_active, G.h_world, G.h_id,
                     (double)G.h_t, G.h_phase, G.h_break, (double)G.h_anim_t,
                     (double)G.h_gameover_t, pclip[0] ? pclip : "-", pok,
                     (double)paw, (double)pah,
                     ce ? (double)ce->art_sx : 0.0);
        }
        if (!go_logged && G.state == ST_GAMEOVER) {
            go_logged = 1;
            int first = 0, count = 0, loop = 1;
            float fps = 12.0f;
            int aok = G.go_loaded &&
                      pack_stream_anim(&G.go_stage, "h/base", &first, &count,
                                       &fps, &loop);
            npc_diag("pvc gameover: id=%d go_loaded=%d anim=%d nf=%d fps=%.2f"
                     " loop=%d", G.gameover_id, G.go_loaded, aok, count,
                     (double)fps, loop);
        }
    }
#endif
    for (int warm_pass = 0; warm_pass < 2; warm_pass++) {
        if (warm_pass == 1) {
            if (G.warm_repaint_state < 0) break;
            /* The warm-up frame drew the play world over the cleared canvas;
             * restore the clear so the repaint below lands on the same pixels
             * the real frame would have. */
            gfx_rect(0, 0, VIEW_W, VIEW_H, 0, 0, 0, 255);
            G.state = G.warm_repaint_state;
            G.warm_repaint_state = -1;
        }
        switch (G.state) {
        case ST_INTRO:
            draw_intro();
            draw_intro_credit();
            break;
        case ST_TITLE:
            draw_title();
            break;
        case ST_OPTION:
            draw_option();
            break;
        case ST_STORY:
            draw_story();
            break;
        case ST_SELECT:
            draw_select();
            break;
        case ST_PLAY:
            if (G.loaded) {
                float shx = 0, shy = 0;
                if (G.shake > 0) {
                    shx = sinf(G.time * 90.0f) * 4.0f * G.shake;
                    shy = cosf(G.time * 70.0f) * 3.0f * G.shake;
                }
                G.camx += shx / PPU;
                G.camy += shy / PPU;
                /* PC sorting: ground layers are behind all actors; see
                 * draw_web_barriers() for the web/actor/damage order. */
                draw_stage();
                draw_web_barriers();
                draw_save_flags();
                draw_props();
                /* The pop renderers are on the Character sorting layer with
                 * order -1, so the authored burst sits behind the clone and
                 * every other actor, not over them. */
                draw_pop_effect();
                draw_enemies();
                draw_breakables();
                /* The Point Light 2D glow is behind Udonge; the star is drawn
                 * by draw_attack_muzzle() after her and after the cave light. */
                draw_attack_glow(sx_of(G.muzzle_x), sy_of(G.muzzle_y),
                                 G.muzzle_t);
                draw_player();
                draw_player_web_overlay();
                draw_bullets();
                draw_stage_foreground();
                draw_save_effects();
                draw_effects();
                draw_damage_numbers();
                draw_cave_light();
                /* Additive shot/saimin effects must run after the cave
                 * multiply, or the darkness pass erases their glow. */
                draw_attack_muzzle();
                draw_saimin_glow_overlay();
                /* RedFlashGimmick's screen effect tints the actor sprites;
                 * drawing it before draw_player left the player uncoloured.
                 * The reference video shows the red veil over her. */
                draw_red_flash();
                G.camx -= shx / PPU;
                G.camy -= shy / PPU;
                        draw_hud();
            } else {
                draw_overlay("NO STAGE DATA", "Run the converter with --raw, then copy its folder.");
            }
            break;
        case ST_H:
            /* The authored H CG is a streamed full-screen scene; it does not
             * depend on stage textures.  Drawing it behind a G.loaded check
             * blanked captures whenever the stage GL cache had been released. */
            draw_h_scene();
            break;
        case ST_PAUSE:
            if (G.loaded) {
                draw_stage();
                draw_web_barriers();
                draw_save_flags();
                draw_props();
                draw_pop_effect();
                draw_enemies();
                draw_breakables();
                draw_attack_glow(sx_of(G.muzzle_x), sy_of(G.muzzle_y),
                                 G.muzzle_t);
                draw_player();
                draw_player_web_overlay();
                draw_bullets();
                draw_stage_foreground();
                draw_save_effects();
                draw_effects();
                draw_damage_numbers();
                draw_cave_light();
                draw_attack_muzzle();
                draw_saimin_glow_overlay();
                draw_red_flash();
            }
            draw_pause_menu();
            break;
        case ST_CLEAR:
            draw_clear();
            break;
        case ST_ENDING:
            draw_ending();
            break;
        case ST_GALLERY:
            draw_gallery();
            break;
        case ST_GAMEOVER:
            draw_gameover();
            break;
        case ST_NO_DATA: {
            /* Vertically centred card: (VIEW_H - 400) / 2 = 70.  Everything
             * here draws from the package (fate_font.png), so the popup works
             * before any game data exists. */
            const float card_y = (VIEW_H - 400.0f) * 0.5f;
            gfx_rect(0, 0, VIEW_W, VIEW_H, 8, 6, 12, 255);
            gfx_rect(96, card_y, 768, 400, 18, 14, 26, 245);
            gfx_rect(96, card_y, 768, 5, 170, 80, 210, 255);
            if (G.no_data_reason == NO_DATA_PACK) {
                /* The folder exists; a pack inside it failed to load. */
                draw_pc_center("GAME DATA IS INCOMPLETE", card_y + 36, 2.3f, 255, 130, 130, 255);
                draw_pc_center("A stage pack could not be loaded.", card_y + 110, 1.3f, 210, 210, 225, 255);
                draw_pc_center("Re-run tools/udonge_pack.py --raw on your PC", card_y + 148, 1.25f, 190, 190, 205, 255);
                draw_pc_center("ux0:/data/Interspecies Cave", card_y + 190, 1.6f, 255, 255, 255, 255);
                draw_pc_center("Circle  BACK", card_y + 350, 1.7f, 255, 255, 255, 255);
            } else {
                draw_pc_center("GAME DATA NOT FOUND", card_y + 36, 2.6f, 255, 130, 130, 255);
                draw_pc_center("Copy the converted data folder to:", card_y + 110, 1.3f, 210, 210, 225, 255);
                draw_pc_center("ux0:/data/Interspecies Cave", card_y + 148, 1.9f, 255, 255, 255, 255);
                draw_pc_center("manifest.json must be directly inside.", card_y + 190, 1.1f, 175, 175, 195, 255);
                if (G.folder_ok) {
                    draw_pc_center("The folder has been created for you.", card_y + 230, 1.2f, 200, 200, 215, 255);
                    draw_pc_center("See README-FIRST.txt in that folder.", card_y + 262, 1.15f, 175, 175, 195, 255);
                } else {
                    draw_pc_center("The folder could not be created.", card_y + 230, 1.2f, 240, 180, 160, 255);
                    draw_pc_center("Create it manually, then copy the data.", card_y + 262, 1.15f, 220, 180, 160, 255);
                }
                draw_pc_center("X  EXIT", card_y + 350, 1.7f, 255, 255, 255, 255);
            }
            break;
        }
        default:
            break;
        }
    }
    draw_tile_fade();
    gfx_frame_end();
    if (G.h_pending) {
        /* Full-screen capture CGs pay their sheet/stage upload here, so paint
         * the cut black first.  The red slime's in-world engulf (scene 8) has
         * no such cost and goes straight in. */
        int scene = G.h_pending;
        G.h_pending = 0;
        /* The red slime's engulf keeps the stage and only uploads a few
         * sheets per phase, so it has no upload cost to hide: going straight
         * in is what removes the black flash after her ball hits. */
        if (scene != 8) {
            gfx_frame_begin();
            gfx_frame_end();
        }
        start_h(scene);
    }
}

int game_wants_exit(void) { return G.exit_flag; }

void game_set_no_data(int folder_ok)
{
    G.folder_ok = folder_ok;
    /* fate_font.png ships inside the package, so the popup can draw text
     * before any data folder exists. */
    load_package_font();
    G.no_data = 1;
    G.no_data_reason = NO_DATA_FOLDER;
    /* Keep the launch sequence running when it already started; otherwise
     * (splash art unavailable) show the popup immediately. */
    if (G.state != ST_INTRO) G.state = ST_NO_DATA;
}

/* Hardware diagnostics: writes ux0:/data/Interspecies Cave/boot.log once per
 * launch with the result of every package read and the state of the boot
 * assets.  Vita3K and the Vita do not always agree on which mount the app may
 * read, so both candidate paths are recorded. */
/* Reports every root the loader would try for one package-relative path. */
static void log_pack_read(FILE *f, const char *rel)
{
    char path[256];
    for (int i = 0; i < PACK_ROOTS_N; i++) {
        snprintf(path, sizeof(path), "%s/%s", PACK_ROOTS[i], rel);
        errno = 0;
        FILE *p = fopen(path, "rb");
        if (!p) {
            fprintf(f, "  %-54s MISS errno=%d\n", path, errno);
            continue;
        }
        long n = -1;
        if (fseek(p, 0, SEEK_END) == 0) n = ftell(p);
        fclose(p);
        fprintf(f, "  %-54s %ld bytes\n", path, n);
    }
}

/* Diagnostics only: it reports state, it never loads anything, so a logged
 * value is what the launch actually reached. */
void game_log_boot(int have_data, int folder_ok)
{
    FILE *f = fopen(UDONGE_DATA_DIR "/boot.log", "w");
    if (!f) return;
    fprintf(f, "Interspecies Cave - boot log\n\nreads:\n");
    log_pack_read(f, "sce_sys/fate_font.png");
    log_pack_read(f, "sce_sys/intro/splash_port.rgb");
    log_pack_read(f, "sce_sys/fade.rgb");
    fprintf(f, "  %-54s %s\n", UDONGE_DATA_DIR "/manifest.json",
            have_data ? "present" : "MISS");
    fprintf(f, "\nstate at startup (0 = not loaded yet):\n");
    fprintf(f, "  folder_ok=%d\n", folder_ok);
    fprintf(f, "  splash: ok=%d tex=%u %dx%d\n", G.ui_intro_ok,
            (unsigned)G.ui_intro_port.tex, G.ui_intro_port.w,
            G.ui_intro_port.h);
    fprintf(f, "  font:   ok=%d tex=%u %dx%d\n", G.ui_fate_font_ok,
            (unsigned)G.ui_fate_font.tex, G.ui_fate_font.w,
            G.ui_fate_font.h);
    fprintf(f, "  fade:   ok=%d tex=%u\n", G.fade_mask_ok,
            (unsigned)G.fade_mask.tex);
    fclose(f);
}

#if UDONGE_PREVIEW
/* Preview modes that boot straight into a stage; the list lives here so the
 * boot chain and preview_stage_index() cannot drift apart. */
#define PREVIEW_STAGE_BOOT (UDONGE_PREVIEW == 19 || UDONGE_PREVIEW == 20 || \
    UDONGE_PREVIEW == 21 || UDONGE_PREVIEW == 22 || UDONGE_PREVIEW == 24 || \
    UDONGE_PREVIEW == 49 || UDONGE_PREVIEW == 50 || UDONGE_PREVIEW == 52 || \
    UDONGE_PREVIEW == 53 || UDONGE_PREVIEW == 54 || UDONGE_PREVIEW == 55 || \
    UDONGE_PREVIEW == 56 || UDONGE_PREVIEW == 57 || UDONGE_PREVIEW == 58 || \
    UDONGE_PREVIEW == 59 || UDONGE_PREVIEW == 60 || UDONGE_PREVIEW == 78 || \
    UDONGE_PREVIEW == 109 || \
    UDONGE_PREVIEW == 90 || UDONGE_PREVIEW == 92 || UDONGE_PREVIEW == 94 || \
    UDONGE_PREVIEW == 98 || UDONGE_PREVIEW == 99 || UDONGE_PREVIEW == 100 || \
    UDONGE_PREVIEW == 102)

/* Stage a preview boots into (0 = Stage 1, the default for the probes). */
static int preview_stage_index(void)
{
    switch (UDONGE_PREVIEW) {
    case 49: case 52: case 53: case 55: case 56: case 58: case 59: case 60:
    case 50:
        return 3;
    case 78:
    case 90:
    case 92:
    case 94:
    case 98:
    case 100:
    case 102:
        return 1;
    case 57:
    case 99:
    case 109:
        return 4;
    default:
        return 0;
    }
}
#endif

int game_init(void)
{
    memset(&G, 0, sizeof(G));
    G.hud_canvas_alpha = 1.0f;
    G.hud_fade_start = G.hud_fade_target = 1.0f;
    G.hud_fade_t = 1.0f;
    G.warm_repaint_state = -1;   /* no load-screen warm-up frame pending */
    G.hud_anim_clip = -1;
    G.state = ST_TITLE;
    G.sel = 0;
    G.stage_index = 0;
    /* Keep effects below the music's peak so a full-scale footstep or boss
     * effect cannot hit the mixer's clamp and crackle. */
    G.bgm_volume = 7;
    G.se_volume = 5;
    G.maxhp = g_player_hp;
    G.hp = g_player_hp;
    load_stats();
    load_save();
    audio_apply_volumes();
    load_intro_assets();
#ifdef UDONGE_PREVIEW
    npc_diag_mem("preview init before ui");
    load_ui_assets();
    g_ui_assets_loaded = 1;
    load_actor_pack();
    g_boot_loading_done = 1;
    npc_diag_mem("preview init after ui+actors");
#if UDONGE_PREVIEW == 2
    G.clear_stage = 1;
    load_clear_assets();
    G.state = ST_CLEAR;
    G.time = 1.0f;
#elif UDONGE_PREVIEW == 3
    G.cleared = (1 << 3) | (1 << 4) | (1 << 5);
    G.ed_seen = 1;
    G.fucked = 0x1FFFF;
    enter_gallery();
#elif UDONGE_PREVIEW == 4
    enter_ending();
#elif UDONGE_PREVIEW == 5
    enter_story();
#elif UDONGE_PREVIEW == 6
    G.cleared = (1 << 3) | (1 << 4) | (1 << 5);
    enter_stage_select();
#elif UDONGE_PREVIEW == 30
     * teardown: Stage 3 (fifteen e13 props), Boss 1 (runtime e41 arms), then
     * Stage 3 again through load_stage() without a release_stage_art() call. */
    load_stage(2);
    npc_diag("preview stage3 sequence: state=%d loaded=%d", G.state, G.loaded);
    npc_diag_mem("preview after restart sequence");
    if (G.state != ST_NO_DATA) G.state = ST_PLAY;
#elif PREVIEW_STAGE_BOOT
#if UDONGE_PREVIEW == 90 || UDONGE_PREVIEW == 92 || UDONGE_PREVIEW == 94 || \
    UDONGE_PREVIEW == 98 || UDONGE_PREVIEW == 99 || UDONGE_PREVIEW == 100 || \
    UDONGE_PREVIEW == 102 || UDONGE_PREVIEW == 109
    /* The load-screen warm-up repaints the state that was current before the
     * stage load.  Without title assets that repaint releases the stage, so
     * enter play first for this Stage-2 probe. */
    G.state = ST_PLAY;
#endif
    load_stage(preview_stage_index());
    npc_diag("preview stage: state=%d loaded=%d", G.state, G.loaded);
    npc_diag_mem("preview after stage");
    if (G.state != ST_NO_DATA) G.state = ST_PLAY;
#if UDONGE_PREVIEW == 90
    npc_diag("p90 stage2 start px=%.2f py=%.2f", (double)G.px, (double)G.py);
#endif
#if UDONGE_PREVIEW == 94
    npc_diag("p94 stage2 start px=%.2f py=%.2f", (double)G.px, (double)G.py);
#endif
#if UDONGE_PREVIEW == 92
    if (G.state == ST_PLAY) {
        G.px = 40.0f; G.py = -11.5f;
        G.pvx = G.pvy = 0.0f;
        G.camx = 40.0f; G.camy = -11.0f;
        G.nenemies = 0;
        npc_diag("p92 stage2 field start px=%.2f py=%.2f",
                 (double)G.px, (double)G.py);
    }
#endif
#if UDONGE_PREVIEW == 99
    /* Boss 2 gravity probe: no player input; the scripted kill sets the boss
     * 3 units up so the fall can be logged against the arena floor. */
    if (G.state == ST_PLAY) {
        G.px = -8.0f; G.py = -2.0f;
        G.pvx = G.pvy = 0.0f;
        G.down = 0;
        G.camx = 0.0f; G.camy = 0.0f;
        start_boss_fight();
        G.boss_state = 2;
        G.boss_intro_t = 1.0f;
        G.boss_light_t = 1.5f;
        G.invuln = 99999;
        for (int i = 0; i < G.nenemies; i++) {
            if (!G.enemies[i].boss) continue;
            G.enemies[i].active = 1;
            G.enemies[i].on_ground = 0;
            G.enemies[i].y = 3.0f;
            G.enemies[i].vy = 0.0f;
            npc_diag("p99 setup boss x=%.3f y=%.3f",
                     (double)G.enemies[i].x, (double)G.enemies[i].y);
        }
    }
#endif
#if UDONGE_PREVIEW == 54
    /* Frame-time probe for the enemy-heavy fight: drop the player into the
     * densest Stage 1 enemy cluster and hold fire (see update_play). */
    if (G.state == ST_PLAY) {
        int best = -1, best_n = -1;
        for (int i = 0; i < G.nenemies; i++) {
            if (G.enemies[i].dead) continue;
            int n = 0;
            for (int j = 0; j < G.nenemies; j++) {
                if (G.enemies[j].dead) continue;
                float dx = G.enemies[j].x - G.enemies[i].x;
                float dy = G.enemies[j].y - G.enemies[i].y;
                if (dx * dx + dy * dy < 100.0f) n++;
            }
            if (n > best_n) { best_n = n; best = i; }
        }
        if (best >= 0) {
            G.px = G.safe_x = G.enemies[best].x - 2.0f;
            G.py = G.safe_y = G.enemies[best].y;
            G.pvx = G.pvy = 0.0f;
            G.camx = G.px;
            G.camy = G.py;
            npc_diag("p54 cluster: enemies=%d at (%.2f, %.2f)", best_n,
                     (double)G.enemies[best].x, (double)G.enemies[best].y);
        }
    }
#endif
#if UDONGE_PREVIEW == 24
    /* Stand on the authored ItemHpRecover trigger so the normal pickup path
     * (HPRec + RecoveryEffect) runs and can be captured. */
    if (G.state == ST_PLAY) {
        for (int i = 0; i < G.nprops; i++) {
            Prop *p = &G.props[i];
            if (p->active && p->type == 3) {
                G.px = G.safe_x = p->x;
                G.py = G.safe_y = p->y;
                G.pvx = G.pvy = 0.0f;
                G.camx = G.px;
                G.camy = G.py;
                G.hp = 1;
                break;
            }
        }
    }
#endif
#if UDONGE_PREVIEW == 20 || UDONGE_PREVIEW == 21
    /* Controlled verification: start just above the authored SurinukeHit
     * platform around x=66, then land, jump, shoot and capture. */
    G.px = G.safe_x = 66.0f;
    G.py = G.safe_y = 5.4f;
    G.pvx = G.pvy = 0.0f;
    G.on_ground = 0;
    G.camx = G.px;
    G.camy = G.py;
#endif
#else
    G.state = ST_TITLE;
    G.time = 0;
#endif
    if (G.state == ST_TITLE) title_music();
    return 1;
#endif
    if (G.ui_intro_ok) {
        G.state = ST_INTRO;
        G.intro_phase = 0;
        G.intro_t = 0.0f;
        G.time = 0;
    } else {
        load_ui_assets();
        g_ui_assets_loaded = 1;
        load_actor_pack();
        g_boot_loading_done = 1;
        G.state = ST_TITLE;
        G.time = 0;
    }
    if (G.state == ST_TITLE) title_music();
    return 1;
}
