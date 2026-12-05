/* lrrec: headless libretro recorder.
 *
 *   lrrec core.so content frames outdir [-i input.txt] [-s WxH] [-p next,buf,rec,from] [key=val ...]
 *
 * Build: gcc -O2 -Wall -I<the folder of the core's libretro.h> -o lrrec tools/lrrec.c -ldl
 *
 * Runs the core for `frames` frames with no window and no audio device and
 * writes, into outdir:
 *   video.mkv   every frame, lossless (ffmpeg, x264 crf 0), at the core's
 *               field rate
 *   audio.raw   every sample the core produced, s16le stereo
 *   info.txt    width height fps sample_rate frames
 *   save.eep    the first 128 bytes of SAVE_RAM (the cart EEPROM)
 *
 * The emulated machine's time is the only clock: picture and sound come
 * from the same frames, so they are in sync by construction.
 *
 * input.txt: one press per line, "port first last buttons", frames
 * inclusive, buttons a comma list of up down left right a b c pause
 * option (Jaguar names; mapped to the core's default RetroPad layout).
 * '#' starts a comment.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/stat.h>
#include "libretro.h"

static char *opts[64][2];
static int nopts;
static const char *sysdir = "sysd";
static enum retro_pixel_format pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;

static bool env(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = sysdir;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        pixfmt = *(enum retro_pixel_format *)data;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        for (int i = 0; i < nopts; i++)
            if (!strcmp(opts[i][0], v->key)) {
                v->value = opts[i][1];
                return true;
            }
        v->value = NULL;
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = false;          /* we want every frame */
        return true;
    default:
        return false;
    }
}

/* ---- video: frames converted to BGRA, centred on a fixed canvas (the
 * core's frame size changes when the game sets its video mode), piped to
 * ffmpeg ---- */
static FILE *vpipe;
static unsigned vw = 352, vh = 240;      /* -s WxH */
static uint8_t *frame;                  /* vw*vh*4, the last frame (for dupes) */
static long nvframes;
static long cur_frame;
static char outdir[512];
static double fps;

static void open_video(void)
{
    char cmd[1024];
    unsigned w = vw, h = vh;
    frame = calloc((size_t)w * h, 4);
    snprintf(cmd, sizeof cmd,
             "ffmpeg -loglevel error -y -f rawvideo -pix_fmt bgra -s %ux%u "
             "-framerate %.6f -i - -c:v libx264 -preset ultrafast -crf 0 "
             "-pix_fmt yuv444p '%s/video.mkv'", w, h, fps, outdir);
    vpipe = popen(cmd, "w");
    if (!vpipe) {
        perror("ffmpeg");
        exit(1);
    }
}

static void vid(const void *d, unsigned w, unsigned h, size_t pitch)
{
    static unsigned lw, lh;
    if (getenv("LRREC_SIZES") && d && (w != lw || h != lh)) {
        fprintf(stderr, "frame %ld: %ux%u\n", cur_frame, w, h);
        lw = w; lh = h;
    }
    if (!vpipe)
        open_video();
    if (d) {
        int ox = ((int)w - (int)vw) / 2, oy = ((int)h - (int)vh) / 2;
        for (unsigned cy = 0; cy < vh; cy++) {
            uint8_t *o = frame + (size_t)cy * vw * 4;
            int y = (int)cy + oy;
            for (unsigned cx = 0; cx < vw; cx++, o += 4) {
                uint32_t r = 0, g = 0, b = 0;
                int x = (int)cx + ox;
                if (y >= 0 && x >= 0 && y < (int)h && x < (int)w) {
                    if (pixfmt == RETRO_PIXEL_FORMAT_XRGB8888) {
                        uint32_t p = ((const uint32_t *)((const uint8_t *)d + y * pitch))[x];
                        r = (p >> 16) & 255; g = (p >> 8) & 255; b = p & 255;
                    } else if (pixfmt == RETRO_PIXEL_FORMAT_RGB565) {
                        uint16_t p = ((const uint16_t *)((const uint8_t *)d + y * pitch))[x];
                        r = (p >> 11) << 3; g = ((p >> 5) & 63) << 2; b = (p & 31) << 3;
                    } else {
                        uint16_t p = ((const uint16_t *)((const uint8_t *)d + y * pitch))[x];
                        r = ((p >> 10) & 31) << 3; g = ((p >> 5) & 31) << 3; b = (p & 31) << 3;
                    }
                }
                o[0] = (uint8_t)b; o[1] = (uint8_t)g; o[2] = (uint8_t)r; o[3] = 255;
            }
        }
    }
    fwrite(frame, 4, (size_t)vw * vh, vpipe);   /* d == NULL: repeat */
    nvframes++;
}

/* ---- audio ---- */
static FILE *afile;
static size_t audb(const int16_t *d, size_t f)
{
    fwrite(d, 4, f, afile);
    return f;
}
static void aud(int16_t l, int16_t r)
{
    int16_t s[2] = { l, r };
    fwrite(s, 4, 1, afile);
}

/* ---- scripted input ---- */
typedef struct { int port; long first, last; unsigned mask; } Press;
static Press presses[4096];
static int npresses;

static const struct { const char *name; unsigned id; } names[] = {
    { "up", RETRO_DEVICE_ID_JOYPAD_UP }, { "down", RETRO_DEVICE_ID_JOYPAD_DOWN },
    { "left", RETRO_DEVICE_ID_JOYPAD_LEFT }, { "right", RETRO_DEVICE_ID_JOYPAD_RIGHT },
    { "a", RETRO_DEVICE_ID_JOYPAD_A }, { "b", RETRO_DEVICE_ID_JOYPAD_B },
    { "c", RETRO_DEVICE_ID_JOYPAD_Y }, { "pause", RETRO_DEVICE_ID_JOYPAD_SELECT },
    { "option", RETRO_DEVICE_ID_JOYPAD_START },
    /* the core's default keypad keys: X 0, L 1, R 2, L2 3, R2 4, L3 5, R3 6 */
    { "k0", RETRO_DEVICE_ID_JOYPAD_X }, { "k1", RETRO_DEVICE_ID_JOYPAD_L },
    { "k2", RETRO_DEVICE_ID_JOYPAD_R }, { "k3", RETRO_DEVICE_ID_JOYPAD_L2 },
    { "k4", RETRO_DEVICE_ID_JOYPAD_R2 }, { "k5", RETRO_DEVICE_ID_JOYPAD_L3 },
    { "k6", RETRO_DEVICE_ID_JOYPAD_R3 },
};

static void load_input(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[256];
    if (!f) {
        perror(path);
        exit(1);
    }
    while (fgets(line, sizeof line, f) && npresses < 4096) {
        Press *p = &presses[npresses];
        char btn[128], *t;
        char *hash = strchr(line, '#');
        if (hash)
            *hash = 0;
        if (sscanf(line, "%d %ld %ld %127s", &p->port, &p->first, &p->last, btn) != 4)
            continue;
        p->mask = 0;
        for (t = strtok(btn, ","); t; t = strtok(NULL, ",")) {
            size_t k;
            for (k = 0; k < sizeof names / sizeof names[0]; k++)
                if (!strcmp(t, names[k].name))
                    break;
            if (k == sizeof names / sizeof names[0]) {
                fprintf(stderr, "%s: unknown button '%s'\n", path, t);
                exit(1);
            }
            p->mask |= 1u << names[k].id;
        }
        npresses++;
    }
    fclose(f);
}

static void inpoll(void) {}
static int16_t inst(unsigned port, unsigned dev, unsigned idx, unsigned id)
{
    (void)idx;
    if (dev != RETRO_DEVICE_JOYPAD)
        return 0;
    for (int i = 0; i < npresses; i++) {
        const Press *p = &presses[i];
        if ((unsigned)p->port != port || cur_frame < p->first || cur_frame > p->last)
            continue;
        if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
            /* a bitmask query: OR of every active press on this port */
            unsigned m = 0;
            for (int j = 0; j < npresses; j++)
                if ((unsigned)presses[j].port == port && cur_frame >= presses[j].first
                    && cur_frame <= presses[j].last)
                    m |= presses[j].mask;
            return (int16_t)m;
        }
        if (p->mask & (1u << id))
            return 1;
    }
    return 0;
}

#define SYM(n) n##_t n = (n##_t)dlsym(h, #n); if (!n) { fprintf(stderr, "no %s\n", #n); return 1; }
typedef void (*retro_set_environment_t)(retro_environment_t);
typedef void (*retro_set_video_refresh_t)(retro_video_refresh_t);
typedef void (*retro_set_audio_sample_t)(retro_audio_sample_t);
typedef void (*retro_set_audio_sample_batch_t)(retro_audio_sample_batch_t);
typedef void (*retro_set_input_poll_t)(retro_input_poll_t);
typedef void (*retro_set_input_state_t)(retro_input_state_t);
typedef void (*retro_init_t)(void);
typedef bool (*retro_load_game_t)(const struct retro_game_info *);
static long p_next, p_buf, p_rec, p_from;
typedef void (*retro_run_t)(void);
typedef void (*retro_get_system_av_info_t)(struct retro_system_av_info *);
typedef void *(*retro_get_memory_data_t)(unsigned);
typedef size_t (*retro_get_memory_size_t)(unsigned);
typedef void (*retro_unload_game_t)(void);

int main(int argc, char **argv)
{
    int i = 5;
    if (argc < 5) {
        fprintf(stderr, "usage: lrrec core.so content frames outdir [-i input.txt] [-s WxH] [key=val ...]\n");
        return 2;
    }
    snprintf(outdir, sizeof outdir, "%s", argv[4]);
    mkdir(outdir, 0755);
    while (i + 1 < argc && argv[i][0] == '-') {
        if (!strcmp(argv[i], "-i"))
            load_input(argv[i + 1]);
        else if (!strcmp(argv[i], "-s"))
            sscanf(argv[i + 1], "%ux%u", &vw, &vh);
        else if (!strcmp(argv[i], "-p"))    /* -p next,buf,record,from: the ROM's profile ring drained each frame */
            sscanf(argv[i + 1], "%li,%li,%li,%li", &p_next, &p_buf, &p_rec, &p_from);
        else {
            fprintf(stderr, "unknown flag %s\n", argv[i]);
            return 2;
        }
        i += 2;
    }
    for (; i < argc && nopts < 64; i++) {
        char *e = strchr(argv[i], '=');
        if (!e) {
            fprintf(stderr, "bad option %s\n", argv[i]);
            return 2;
        }
        *e = 0;
        opts[nopts][0] = argv[i];
        opts[nopts++][1] = e + 1;
    }
    void *h = dlopen(argv[1], RTLD_NOW);
    if (!h) {
        fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    SYM(retro_set_environment) SYM(retro_set_video_refresh) SYM(retro_set_audio_sample)
    SYM(retro_set_audio_sample_batch) SYM(retro_set_input_poll) SYM(retro_set_input_state)
    SYM(retro_init) SYM(retro_load_game) SYM(retro_run) SYM(retro_get_system_av_info)
    SYM(retro_get_memory_data) SYM(retro_get_memory_size) SYM(retro_unload_game)
    retro_set_environment(env);
    retro_set_video_refresh(vid);
    retro_set_audio_sample(aud);
    retro_set_audio_sample_batch(audb);
    retro_set_input_poll(inpoll);
    retro_set_input_state(inst);
    retro_init();

    FILE *f = fopen(argv[2], "rb");
    if (!f) {
        perror(argv[2]);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    void *buf = malloc(n);
    if (fread(buf, 1, n, f) != (size_t)n) {
        perror("read");
        return 1;
    }
    fclose(f);
    struct retro_game_info gi = { argv[2], buf, (size_t)n, NULL };
    if (!retro_load_game(&gi)) {
        fprintf(stderr, "load failed\n");
        return 1;
    }
    struct retro_system_av_info av;
    retro_get_system_av_info(&av);
    fps = av.timing.fps;

    char path[600];
    snprintf(path, sizeof path, "%s/audio.raw", outdir);
    afile = fopen(path, "wb");
    long frames = atol(argv[3]);
    FILE *pf = NULL, *pi = NULL;
    unsigned char *ram = NULL;
    if (p_next) {
        snprintf(path, sizeof path, "%s/pcprof.bin", outdir);
        pf = fopen(path, "wb");
        snprintf(path, sizeof path, "%s/pcprof.idx", outdir);
        pi = fopen(path, "w");
    }
    for (cur_frame = 0; cur_frame < frames; cur_frame++) {
        retro_run();
        if (pf) {
            if (!ram)
                ram = retro_get_memory_data(2 /* RETRO_MEMORY_SYSTEM_RAM */);
            if (ram) {
                unsigned char *q = ram + p_next;
                long nx = (long) q[0] << 24 | q[1] << 16 | q[2] << 8 | q[3];
                if (nx >= p_buf + p_rec && nx < 0x200000) {
                    if (cur_frame >= p_from)
                        for (long a = p_buf; a + p_rec <= nx; a += p_rec) {
                            fwrite(ram + a, 1, p_rec, pf);
                            fprintf(pi, "%ld\n", cur_frame);
                        }
                    q[0] = p_buf >> 24; q[1] = p_buf >> 16; q[2] = p_buf >> 8; q[3] = p_buf;
                }
            }
        }
    }
    if (pf) { fclose(pf); fclose(pi); }
    fclose(afile);
    if (vpipe)
        pclose(vpipe);

    snprintf(path, sizeof path, "%s/info.txt", outdir);
    f = fopen(path, "w");
    fprintf(f, "%u %u %.6f %.3f %ld\n", vw, vh, fps, av.timing.sample_rate, nvframes);
    fclose(f);
    size_t sz = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    void *m = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    if (m && sz) {
        snprintf(path, sizeof path, "%s/save.eep", outdir);
        f = fopen(path, "wb");
        fwrite(m, 1, sz < 128 ? sz : 128, f);
        fclose(f);
    }
    sz = retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM);
    m = retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
    if (m && sz) {
        snprintf(path, sizeof path, "%s/ram.bin", outdir);
        f = fopen(path, "wb");
        fwrite(m, 1, sz, f);
        fclose(f);
    }
    retro_unload_game();
    fprintf(stderr, "%ld frames %ux%u at %.3f fps, audio %.0f Hz\n", nvframes, vw, vh,
            fps, av.timing.sample_rate);
    return 0;
}
