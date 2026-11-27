#include <stdio.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/termios.h>

#define FPS 20.0
#define ZDEPTH_INIT 10.0
#define ZDEPTH_MIN 2.0f    /* deep zoom-in: camera close, scene fills the screen */
#define ZDEPTH_MAX 400.0f  /* wide zoom-out: camera far, perspective flattens */
#define SCALE_INIT 1.0f
#define SCALE_MIN 0.08f    /* rings shrink to a small dot (real zoom-out) */
#define SCALE_MAX 6.0f     /* rings fill the screen (real zoom-in) */

static volatile sig_atomic_t stop = 0;      /* set by SIGINT / SIGQUIT */
static volatile sig_atomic_t resized = 1;

static struct termios orig_termios;
static int raw_mode = 0;

static void on_stop(int sig) {
    (void)sig;
    stop = 1;                               /* handler stays async-signal-safe */
}

static void on_sigwinch(int sig) {
    (void)sig;
    resized = 1;
}

/* ---------- terminal setup / teardown ---------- */

static void enter_raw(void) {
    struct termios t = orig_termios;
    t.c_lflag &= ~(ICANON | ECHO);          /* no line buffering, no echo */
    t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;    /* non-blocking read() */
    tcsetattr(STDIN_FILENO, TCSANOW, &t);   /* NO flush: do not discard a
                                               Ctrl-C typed during startup */
    raw_mode = 1;

    fputs("\x1b[?1049h", stdout);           /* enter alternate screen: enables
                                               mouse reporting in terminals that
                                               gate it on alt-screen (e.g. GNOME) */
    fputs("\x1b[?25l", stdout);             /* hide cursor */
    if (isatty(STDIN_FILENO)) {
        fputs("\x1b[?1006;1015h", stdout);  /* enable extended mouse mode */
        fflush(stdout);
        struct timespec ts = { 0, 20000000 };   /* 20 ms: let the terminal's
                                                   reply arrive */
        nanosleep(&ts, NULL);
        char d[64];
        while (read(STDIN_FILENO, d, sizeof(d)) > 0) { }  /* swallow replies */
    }
}

static void restore_terminal(void) {
    if (raw_mode) {
        tcsetattr(STDIN_FILENO, TCSANOW, &orig_termios);
        raw_mode = 0;
    }
    fputs("\x1b[?1006;1015l", stdout);      /* disable mouse tracking */
    fputs("\x1b[?25h", stdout);            /* show cursor */
    fputs("\x1b[?1049l", stdout);          /* leave alternate screen: restores
                                             your scrollback history intact */
    fflush(stdout);
}

/* ---------- size ---------- */

static int term_w = 78, term_h = 24;

static void fetch_size(void) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        term_w = ws.ws_col;
        term_h = ws.ws_row;
        if (term_h > 1) term_h -= 1;        /* leave a row so no auto-scroll */
    }
}

/* ---------- timing ---------- */

static double now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static void precise_sleep(double seconds) {
    if (seconds <= 0.0) return;
    struct timespec ts;
    ts.tv_sec  = (time_t)seconds;
    ts.tv_nsec = (long)((seconds - (double)ts.tv_sec) * 1e9);
    nanosleep(&ts, NULL);
}

/* ---------- rendering ---------- */

static const char *ramp = " .:-=+*#%@";
static char canvas[200][400];
static float depthbuf[200][400];
static int W = 78, H = 23;
static float zdepth = ZDEPTH_INIT;
static float scale = SCALE_INIT;   /* scene size: real zoom-out shrinks the rings */

static void plot(float x, float y, float z) {
    float s = zdepth / (z + zdepth);        /* pinhole perspective */
    int px = (int)(W/2 + x * s * W/6.0 * scale);
    int py = (int)(H/2 - y * s * H/3.0 * scale);
    if (px < 0 || px >= W || py < 0 || py >= H) return;
    if (z < depthbuf[py][px]) {
        depthbuf[py][px] = z;
        int idx = (int)((z + zdepth) / zdepth * 9.5);
        if (idx < 0) idx = 0;
        if (idx > 9) idx = 9;
        canvas[py][px] = ramp[idx];
    }
}

static void torus(float a, float b, float R, float r, float tA, float tB) {
    float ca = cos(a), sa = sin(a), cb = cos(b), sb = sin(b);
    float x = (R + r*cb) * ca;
    float y = r * sb;
    float z = (R + r*cb) * sa;
    /* rotate about X, then Y */
    float y2 = y*cos(tA) - z*sin(tA);
    float z1 = y*sin(tA) + z*cos(tA);
    float x2 = x*cos(tB) + z1*sin(tB);
    float z2 = -x*sin(tB) + z1*cos(tB);
    plot(x2, y2, z2);
}

static void render_frame(long frame) {
    for (int i = 0; i < H; i++)
        for (int j = 0; j < W; j++) {
            canvas[i][j] = ' ';
            depthbuf[i][j] = 1e9f;
        }

    float t = frame * 0.12f;
    for (int u = 0; u < 60; u++) {
        float a = u / 60.0f * 2.0f * M_PI;
        for (int v = 0; v < 18; v++) {
            float b = v / 18.0f * 2.0f * M_PI;
            torus(a, b, 1.4f, 0.35f, t,      t*0.7f);   /* big ring */
            torus(a, b, 0.6f, 0.22f, -t*1.3f, t*0.4f);  /* small ring */
        }
    }

    fputs("\x1b[H\x1b[2J", stdout);         /* home + clear inside alt screen */
    for (int i = 0; i < H; i++) {
        for (int j = 0; j < W; j++) putchar(canvas[i][j]);
        putchar('\n');
    }
    fflush(stdout);
}

/* ---------- mouse: wheel zoom, persistent buffer across frames ---------- */

static char mouse_buf[256];
static ssize_t mouse_len = 0;
static ssize_t consumed = 0;   /* bytes before this point already processed */

static void apply_zoom(int btn) {
    if (btn == 64) {                         /* wheel up / Up key: zoom in */
        zdepth *= 0.72f;
        scale *= 1.25f;                      /* rings grow toward the screen edge */
    } else if (btn == 65) {                  /* wheel down / Down key: zoom out */
        zdepth *= 1.38f;
        scale *= 0.80f;                      /* rings shrink toward a dot */
    }
    if (zdepth < ZDEPTH_MIN) zdepth = ZDEPTH_MIN;
    if (zdepth > ZDEPTH_MAX) zdepth = ZDEPTH_MAX;
    if (scale < SCALE_MIN) scale = SCALE_MIN;
    if (scale > SCALE_MAX) scale = SCALE_MAX;
}

static void poll_mouse(void) {
    if (mouse_len > 0) memmove(mouse_buf, mouse_buf + consumed, mouse_len - consumed);
    mouse_len -= consumed;
    consumed = 0;

    ssize_t n = read(STDIN_FILENO, mouse_buf + mouse_len,
                     sizeof(mouse_buf) - mouse_len);
    if (n > 0) mouse_len += n;

    /* scan from the start: data kept from the previous frame completes any
       sequence split across reads */
    for (ssize_t i = 0; i < mouse_len; i++) {
        /* arrow keys: ESC [ A (Up) / ESC [ B (Down). GNOME Terminal converts
           wheel events into these, so they act as zoom here too. */
        if (mouse_buf[i] == 'A' && i >= 2 && mouse_buf[i-1] == '[' &&
            mouse_buf[i-2] == '\x1b') {
            apply_zoom(64);
            consumed = i + 1;
        } else if (mouse_buf[i] == 'B' && i >= 2 && mouse_buf[i-1] == '[' &&
                   mouse_buf[i-2] == '\x1b') {
            apply_zoom(65);
            consumed = i + 1;
        }
        if (mouse_buf[i] == 'M' || mouse_buf[i] == 'm') {
            ssize_t j = i - 1;
            while (j >= 0 && !(mouse_buf[j] == '\x1b' && j + 2 < i &&
                   mouse_buf[j+1] == '[' && mouse_buf[j+2] == '<')) j--;
            if (j >= 0) apply_zoom(atoi(&mouse_buf[j+3]));
            /* everything through this terminator is processed, even if the
               sequence was malformed — never keep it, never let it grow */
            consumed = i + 1;
        }
    }

    if (mouse_len == (ssize_t)sizeof(mouse_buf)) {   /* buffer saturated: flush
                                                        the tty queue so Ctrl-C
                                                        bytes are never starved */
        char d[64];
        for (int guard = 0; guard < 8; guard++)
            if (read(STDIN_FILENO, d, sizeof(d)) <= 0) break;
        mouse_len = 0;
    }
}



/* ---------- main: runs until Ctrl-C ---------- */

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);

    /* save terminal state before we change anything */
    tcgetattr(STDIN_FILENO, &orig_termios);

    /* install signal handlers FIRST: any Ctrl-C before this point would be
       discarded by TCSAFLUSH (it flushes pending input) */
    struct sigaction sa;
    sa.sa_handler = on_stop;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;                        /* NO SA_RESTART: let nanosleep
                                               return EINTR so we wake early */
    sigaction(SIGINT,  &sa, NULL);          /* Ctrl-C  */
    sigaction(SIGQUIT, &sa, NULL);          /* Ctrl-\  */

    struct sigaction sw;
    sw.sa_handler = on_sigwinch;
    sigemptyset(&sw.sa_mask);
    sw.sa_flags = 0;
    sigaction(SIGWINCH, &sw, NULL);

    enter_raw();

    double frame_time = 1.0 / FPS;
    double next = now() + frame_time;
    long frame = 0;

    while (!stop) {                         /* forever: only signals exit */
        if (resized) {
            resized = 0;
            fetch_size();
            W = term_w; H = term_h;
            if (W > 400) W = 400;           /* clamp to fixed canvas buffer */
            if (H > 200) H = 200;
        }

        render_frame(frame++);
        poll_mouse();                       /* drain queued wheel events */

        double delay = next - now();
        if (delay > 0) precise_sleep(delay);
        next += frame_time;
    }

    restore_terminal();
    printf("clean exit\n");
    fflush(stdout);
    return 0;
}
