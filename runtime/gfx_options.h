/* Track O (options), first set: config\graphics.ini. See gfx_options.c and plan\phases\O1_options.md. */
#ifndef GFX_OPTIONS_H
#define GFX_OPTIONS_H
typedef struct {
    char path[260];
    int renderer;            /* 0 Vulkan (default), 1 OpenGL                               env SSBU_RENDERER=vk|gl wins */
    int window_mode;         /* 0 windowed, 1 borderless (desktop size), 2 fullscreen (borderless, topmost, covering the monitor) */
    int width, height;       /* client size of the windowed mode */
    int present;             /* 0 clock (mailbox, else immediate, paced by our 60 Hz clock), 1 vsync on (fifo), 2 vsync off (immediate), 3 mailbox, 4 display, 5 auto, 6 vrr (clock + immediate);   env SSBU_VK_PRESENT wins */
    char gpu[64];            /* "" = discrete first; an index of the printed list, or a part of the device name   env SSBU_VK_DEVICE wins */
    float scale;             /* internal resolution scale asked for (Vulkan: nvn_vk_draw.c rs_scale, 0.25 .. 2.0 since PR #8 (stephenjayakar); env SSBU_VK_SCALE wins) */
    int handheld;            /* 1: the game is told it runs handheld = it makes its own 1280x720 render targets instead of 1920x1080 */
    int aniso;               /* 0 = the game's own value; 2, 4, 8, 16 = at least that on samplers that filter between mip levels */
    int overlay;             /* 1: frame time in the title bar and a "frame-time:" log line every second */
    int shader_skip;         /* shader_wait: 0 hold (a draw waits for its shader or pipeline: the frame is late), 1 skip (near a fight the draw is left out until they are ready; nvn_vk_m4.c skip_on; env SSBU_VK_NOHOLD wins) */
    int profile;            /* 0 custom (the keys as written), 1 low: scale, aniso and present are set by the profile (gfx_options.c) */
    int shader_prepare;     /* track V session 14 (appended: older objects keep their offsets): 0 first_run (the game is held at its first frame until every shader of the game's data is prepared, once per GPU + driver), 1 background (as before), 2 off;  env SSBU_VK_PREPARE wins */
    int shader_load;        /* 2 background (as start, without holding the first frame); 2026-10-16 (appended): 0 start (on a prepared PC every shader of the game's data is loaded into memory before the first frame, behind a "LOADING SHADERS" screen: no shader work at the loading screens before a fight), 1 loading (as before: each at its loading screen);  env SSBU_VK_LOAD_AT_START=0/1 wins */
    int shader_load_auto;   /* 2026-11-02 (appended): 1 = the file says shader_load = auto (the default): shader_load above is what auto chose for
                             * this PC's memory (1 loading with 16 GB of RAM or less, else 0 start); the F1 menu shows "auto" */
    int ram_gb;             /* (appended) this PC's RAM, GB rounded (GlobalMemoryStatusEx), what auto went by */
    int low_mem;            /* 2026-12-07 (appended): 1 = low-memory mode (graphics.ini low_memory = auto: on under 12 GB of RAM, else off | on | off;
                             * F1 > Graphics, two warnings to turn it on on a PC of 12 GB or more; env SSBU_LOW_MEM=0/1 wins):
                             * no pipeline made ahead from pipes.bin, a container met is not made whole into memory, a stage library only when a
                             * pipeline needs it (nvn_vk_m4.c). Measured on the owner's PC: a rollback fight ~4.7 GB in RAM instead of ~8 GB */
    int low_mem_auto;       /* (appended) what auto chooses on this PC: 1 under 12 GB of RAM */
} GfxOptions;
const GfxOptions *gfx_options(void);      /* any thread; read once (the file is written with defaults when it does not exist) */
/* U1 (settings menu, menu.cpp): the keys of graphics.ini that are not in GfxOptions, and the writer */
int gfx_latency(void);                    /* latency = normal 0 | low 1 | lowest 2 */
int gfx_runahead(void);                   /* runahead = off 0 | on 1 */
int gfx_stats_overlay(void);              /* stats_overlay = off 0 | on 1 (menu.cpp, F2) */
int gfx_menu(void);                       /* menu = off 0 | on 1 (the in-game settings menu, F1) */
int gfx_volume(void);                     /* volume = auto -1 | 0..100 (the copies a person plays; nnaudio.c) */
const char *gfx_language(void);           /* language = auto "" | a language code of the game (nnmisc.c) */
int gfx_unlock_all(void);                 /* unlock_all = off 0 | on 1 (unlock_all.c) */
int gfx_input_delay(void);                /* input_delay = auto 0 | 1..8 frames of online rollback fights (net_session.c), default 3 */
void gfx_set_input_delay(int d);          /* (the F1 menu: used from the next match) */
#define GFX_ONLINE_MENU_SERVER_DEFAULT "160.34.219.118"   /* (2026-11-02) the project's Battle Arenas server (Oracle Cloud, Mexico Central): tools/net/deploy_arenas.sh */
int gfx_online_menu(void);               /* online_menu = off 0 | on 1: the game's own Online menu on our server (F1 > Experimental; from the next start) */
void gfx_online_menu_env(void);          /* (boot.c, first thing) online_menu = on: SSBU_ONLINE_MENU / _SERVER / SSBU_ONLINE set unless given */
int gfx_hall(void);                       /* hall = on: the lobby's halls (several pairs at once); OFF by default */
void gfx_set_hall(int on);                /* (the F1 menu: at once) */
int gfx_rb_delay_only(void);              /* rollback_delay_only = on 1: no rollback ring in online matches, delay-based on this side (~3 GB less) */
int gfx_fight_sound(void);                /* fight_sound = off 0 | on 1: music and effects in online rollback fights (snapshot_ring.c) */
void gfx_set_fight_sound(int on);         /* (the F1 menu: used from the next match) */
int gfx_refresh_switch(void);             /* refresh_switch = auto (1, default) | off (0): display.c sets a k x 60 Hz mode while the game runs */
int gfx_sharpening(void);                 /* sharpening = 0 (off, default) .. 100 (nvn_vk_draw.c sharpen_present) */
int gfx_screenshot_key(void);             /* screenshot_key = F1..F24 (a virtual key code) | off 0; default F12 (nvn_vk_draw.c) */
const char *gfx_screenshot_dir(void);     /* screenshot_dir = a folder (UTF-8) | "" = <exe>\..\screenshots (nvn_vk_draw.c) */
void gfx_set_overlay(int on);             /* frame_time_overlay, changed while running */
int gfx_ini_set(const char *key, const char *value);      /* writes `key = value` into graphics.ini (the line replaced, comments kept; appended when missing); 1 = written */
#endif
