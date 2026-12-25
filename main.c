#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <iopcontrol.h>
#include <iopheap.h>
#include <sbv_patches.h>
#include <debug.h>
#include <netman.h>
#include <ps2ip.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <libpad.h>
#include <libkbd.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <gsToolkit.h>
#include <dirent.h>
#include <sys/time.h>
#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <wolfssl/options.h>
#include <wolfssl/ssl.h>

#define HOST "generativelanguage.googleapis.com"

extern unsigned char DEV9_irx[], NETMAN_irx[], SMAP_irx[], ROOTS_pem[];
extern unsigned char IOMANX_irx[], FILEXIO_irx[], BDM_irx[], BDMFS_irx[], USBD_irx[], USBMASS_irx[];
extern unsigned int size_IOMANX_irx, size_FILEXIO_irx, size_BDM_irx, size_BDMFS_irx, size_USBD_irx, size_USBMASS_irx;
extern unsigned char PS2KBD_irx[];
extern unsigned int size_PS2KBD_irx;
extern unsigned int size_DEV9_irx, size_NETMAN_irx, size_SMAP_irx, size_ROOTS_pem;

static char padbuf[256] __attribute__((aligned(64)));
static char key[256], question[1000], body[70000], request[72000], history[64000], response[32768], answer[4096];
static WOLFSSL_CTX *ctx;
static int bad_depth = -1;

/* Records where verification failed. It never accepts a bad certificate. */
static int note_cert(int ok, WOLFSSL_X509_STORE_CTX *store)
{
    if (!ok) bad_depth = store->error_depth;
    return ok;
}

static void stop(const char *why)
{
    scr_printf("\nFAILED: %s\nTake a photo of this screen.\n", why);
    SleepThread();
}

static void read_key(void)
{
    static const char *paths[] = {"mass:/key.txt", "mass:key.txt", "mass0:/key.txt",
                                  "mc0:/key.txt", "mc1:/key.txt", "key.txt"};
    int i;
    for (i = 0; i < 6 && !key[0]; i++) {
        FILE *f = fopen(paths[i], "r");
        if (!f) continue;
        if (!fgets(key, sizeof(key), f)) key[0] = 0;
        fclose(f);
        key[strcspn(key, "\r\n \t")] = 0;
    }
}

static void load(const char *name, void *irx, unsigned int size)
{
    int result = 0;
    int id = SifExecModuleBuffer(irx, size, 0, NULL, &result);
    scr_printf("  %s: id=%d result=%d\n", name, id, result);
    if (id < 0 || result == 1) stop("driver did not load");
}

static int net_recv(WOLFSSL *ssl, char *buf, int size, void *ctx)
{
    int sock = *(int *)ctx, n;
    struct timeval wait = {40, 0};
    fd_set set;
    FD_ZERO(&set);
    FD_SET(sock, &set);
    if (lwip_select(sock + 1, &set, NULL, NULL, &wait) <= 0)
        return WOLFSSL_CBIO_ERR_CONN_CLOSE;
    n = lwip_recv(sock, buf, size, 0);
    (void)ssl;
    return n > 0 ? n : WOLFSSL_CBIO_ERR_CONN_CLOSE;
}

static int net_send(WOLFSSL *ssl, char *buf, int size, void *ctx)
{
    int n = lwip_send(*(int *)ctx, buf, size, 0);
    (void)ssl;
    return n > 0 ? n : WOLFSSL_CBIO_ERR_CONN_CLOSE;
}

/* Returns only the buttons that were newly pressed. */
static unsigned int pressed(void)
{
    static unsigned int old = 0;
    struct padButtonStatus b;
    unsigned int now, hit;
    int state = padGetState(0, 0);
    usleep(16000);
    if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) return 0;
    if (!padRead(0, 0, &b)) return 0;
    now = 0xffff ^ b.btns;
    hit = now & ~old;
    old = now;
    return hit;
}

/* ---- graphical interface (gsKit) ---- */
#define RGB(r,g,b) GS_SETREG_RGBAQ(r, g, b, 0x80, 0x00)
#define BG     RGB(19, 19, 20)
#define PANEL  RGB(40, 42, 44)
#define BUBBLE RGB(51, 53, 55)
#define BLUE   RGB(66, 133, 244)
#define PURPLE RGB(155, 114, 203)
#define WHITE  RGB(228, 228, 230)
#define GREY   RGB(150, 152, 156)
#define COLS 46

static GSGLOBAL *gs;
static GSFONTM *font;

static void ui_init(void)
{
    gs = gsKit_init_global();
    gs->PrimAlphaEnable = GS_SETTING_ON;
    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);
    font = gsKit_init_fontm();
    gsKit_init_screen(gs);
    gsKit_fontm_upload(gs, font);
    font->Spacing = 0.75f;
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
    gsKit_mode_switch(gs, GS_ONESHOT);
}

static void box(int x, int y, int w, int h, u64 color)
{
    gsKit_prim_sprite(gs, x, y, x + w, y + h, 1, color);
}

#include "ar.h"

static int width(const char *t)
{
    unsigned short g[256];
    int rtl, i, w = 0, n = shape(t, g, &rtl);
    for (i = 0; i < n; i++) w += glyph(g[i])->adv;
    return w;
}

/* English uses the PS2 font; anything else uses ours. */
static void text(int x, int y, float size, u64 color, const char *t)
{
    unsigned short g[256];
    int rtl, i, n, r, a, b;
    const char *p = t;
    while (*p > 0 && *p < 127) p++;
    if (!*p) { gsKit_fontm_print_scaled(gs, font, x, y, 2, size, color, t); return; }
    n = shape(t, g, &rtl);
    for (i = 0; i < n; i++) {
        const glyph_t *q = glyph(g[i]);
        for (r = 0; r < 24; r++)
            for (a = 0; a < 32; a = b + 1) {
                for (b = a; b < 32 && (q->row[r] >> b & 1); b++) {}
                if (b > a) gsKit_prim_sprite(gs, x + a, y + r - 3, x + b + 1, y + r - 1, 2, color);
            }
        x += q->adv;
    }
}

/* Word wrap. Draws lines first..first+max-1 and returns the total. */
static int wrap(const char *s, int x, int y, u64 color, int first, int max)
{
    int total = 0, para_rtl = 0, start = 1;
    while (*s) {
        char line[256];
        const char *p = s, *space = NULL;
        int chars = 0, cut;
        while (*p && *p != '\n' && chars < COLS && p - s < 250) {
            if (*p == ' ') space = p;
            utf8(&p);
            chars++;
        }
        cut = (*p && *p != '\n' && *p != ' ' && space) ? space - s : p - s;
        memcpy(line, s, cut);
        line[cut] = 0;
        if (start) { unsigned short g[256]; shape(line, g, &para_rtl); }
        if (total >= first && total < first + max)
            text(para_rtl ? 590 - width(line) : x, y + (total - first) * 22, 0.55f, color, line);
        total++;
        s += cut;
        while (*s == ' ') s++;
        start = *s == '\n';
        if (start) s++;
    }
    return total;
}

static void ui_begin(void)
{
    gsKit_clear(gs, BG);
    text(40, 24, 0.8f, BLUE, "PS2");
    text(100, 24, 0.8f, PURPLE, "AI");
}

static void ui_end(void)
{
    gsKit_queue_exec(gs);
    gsKit_sync_flip(gs);
}

static const char *tail(const char *s, int chars)
{
    const char *p = s + strlen(s);
    while (p > s && chars) if ((*--p & 0xC0) != 0x80) chars--;
    return p;
}

static void bubble(const char *q)
{
    const char *part = tail(q, 36);
    int w = width(part);
    if (strlen(part) == (size_t)0) return;
    box(550 - w, 60, w + 40, 34, BUBBLE);
    text(570 - w, 68, 0.55f, WHITE, part);
}

/* Special keys arrive as ESC + number (HID code - 0x39). */
#define KEY_F2     (256 + 2)
#define KEY_PGUP   (256 + 18)
#define KEY_DELETE (256 + 19)
#define KEY_PGDN   (256 + 21)
#define KEY_DOWN   (256 + 24)
#define KEY_UP     (256 + 25)

static int kbd_get(void)
{
    static int escape = 0;
    char c;
    while (PS2KbdRead(&c) == 1) {
        if (escape) { escape = 0; return 256 + (unsigned char)c; }
        if (c == 0x1B) escape = 1;
        else return (unsigned char)c;
    }
    return 0;
}

static int arabic = 0;

/* Arabic (101) layout for a USB keyboard. */
static const char *to_arabic(int c)
{
    static const char en[] = "qwertyuiop[]asdfghjkl;'zxcvbnm,./`?HYN";
    static const char *ar[] = {"ض","ص","ث","ق","ف","غ","ع","ه","خ","ح","ج","د","ش","س","ي","ب","ل","ا","ت","ن","م","ك","ط",
        "ئ","ء","ؤ","ر","لا","ى","ة","و","ز","ظ","ذ","؟","أ","إ","آ"};
    const char *p = c ? strchr(en, c) : NULL;
    return p ? ar[p - en] : NULL;
}

static void append(char *out, int *len, int max, const char *s)
{
    int n = strlen(s);
    if (*len + n < max) { strcpy(out + *len, s); *len += n; }
}

static void erase(char *out, int *len)
{
    while (*len && (out[--*len] & 0xC0) == 0x80) {}
    out[*len] = 0;
}

static void keyboard(const char *title, char *out, int max, int hide)
{
    static const char *rows[] = {"1234567890-_", "qwertyuiop.,", "asdfghjkl?!'", "zxcvbnm:;+=@"};
    static const char *grid[4][12] = {{"1","2","3","4","5","6","7","8","9","0","؟","،"},
        {"ض","ص","ث","ق","ف","غ","ع","ه","خ","ح","ج","د"}, {"ش","س","ي","ب","ل","ا","ت","ن","م","ك","ط","ذ"},
        {"ئ","ء","ؤ","ر","ى","ة","و","ز","ظ","أ","إ","آ"}};
    int x = 0, y = 1, shift = 0, len = 0, r, c, draw = 1;
    out[0] = 0;
    for (;;) {
        unsigned int k;
        if (draw) {
            char input[64];
            ui_begin();
            if (hide) {
                text(40, 100, 0.7f, WHITE, title);
                snprintf(input, sizeof(input), "%d characters", len);
            } else {
                if (!history[0]) text(150, 120, 0.9f, BLUE, "Hello, how can I help?");
                else wrap(answer, 40, 70, GREY, 0, 6);
                snprintf(input, sizeof(input), "%s_", len ? tail(out, 40) : "");
            }
            box(30, 212, 580, 36, PANEL);
            text(46, 221, 0.55f, len ? WHITE : GREY, len || hide ? input : "Ask PS2 AI");
            for (r = 0; r < 4; r++)
                for (c = 0; c < 12; c++) {
                    char ch[5] = {rows[r][c], 0};
                    if (shift && ch[0] >= 'a' && ch[0] <= 'z') ch[0] -= 32;
                    if (arabic && !hide) strcpy(ch, grid[r][c]);
                    box(38 + c * 47, 262 + r * 34, 43, 30, (r == y && c == x) ? BLUE : PANEL);
                    text(52 + c * 47, 268 + r * 34, 0.55f, WHITE, ch);
                }
            text(40, 408, 0.42f, GREY, "X type  SQUARE delete  TRIANGLE space  L1 caps  SELECT/F2 language  START send");
            ui_end();
            draw = 0;
        }
        k = pressed();
        {
            int c;
            while ((c = kbd_get()) != 0) {
                const char *a = arabic && !hide ? to_arabic(c) : NULL;
                draw = 1;
                if (c == '\n' || c == '\r') {
                    if (len) return;
                } else if (c == KEY_F2) {
                    arabic = !arabic;
                } else if (c == 8 || c == 127 || c == KEY_DELETE) {
                    erase(out, &len);
                } else if (a) {
                    append(out, &len, max, a);
                } else if (c >= 32 && c < 127) {
                    char one[2] = {c, 0};
                    append(out, &len, max, one);
                }
            }
        }
        if (!k) continue;
        draw = 1;
        if (k & PAD_LEFT) x = (x + 11) % 12;
        if (k & PAD_RIGHT) x = (x + 1) % 12;
        if (k & PAD_UP) y = (y + 3) % 4;
        if (k & PAD_DOWN) y = (y + 1) % 4;
        if (k & PAD_L1) shift = !shift;
        if (k & PAD_SELECT) arabic = !arabic;
        if (k & (PAD_CROSS | PAD_TRIANGLE)) {
            char ch[2] = {(k & PAD_TRIANGLE) ? ' ' : rows[y][x], 0};
            if (shift && ch[0] >= 'a' && ch[0] <= 'z') ch[0] -= 32;
            append(out, &len, max, arabic && !hide && !(k & PAD_TRIANGLE) ? grid[y][x] : ch);
        }
        if (k & PAD_SQUARE) erase(out, &len);
        if ((k & PAD_START) && len) return;
    }
}

/* File browser. Fills key from the chosen file; TRIANGLE gives up. */
static void browse(void)
{
    static char names[64][128];
    static char isdir[64];
    char path[512] = "mass:/";
    int count = 0, sel = 0, i, draw = 1, reload = 1;
    for (;;) {
        unsigned int k;
        if (reload) {
            DIR *d = opendir(path);
            struct dirent *e;
            count = sel = 0;
            while (d && count < 64 && (e = readdir(d))) {
                if (e->d_name[0] == '.') continue;
                snprintf(names[count], 128, "%s", e->d_name);
                isdir[count++] = e->d_type == DT_DIR;
            }
            if (d) closedir(d);
            reload = 0;
            draw = 1;
        }
        if (draw) {
            int first = sel > 14 ? sel - 14 : 0;
            scr_clear();
            scr_printf("\n  Select key.txt\n  %s\n\n", path);
            for (i = first; i < count && i < first + 15; i++)
                scr_printf("  %c %.60s%s\n", i == sel ? '>' : ' ', names[i], isdir[i] ? "/" : "");
            if (!count) scr_printf("  (empty or not readable)\n");
            scr_printf("\n  X open  CIRCLE top  SQUARE USB/memory card  TRIANGLE type\n");
            draw = 0;
        }
        k = pressed();
        if (!k) continue;
        draw = 1;
        if ((k & PAD_UP) && sel > 0) sel--;
        if ((k & PAD_DOWN) && sel < count - 1) sel++;
        if (k & PAD_CIRCLE) { path[strcspn(path, "/") + 1] = 0; reload = 1; }
        if (k & PAD_SQUARE) {
            strcpy(path, path[1] == 'a' ? "mc0:/" : "mass:/");
            reload = 1;
        }
        if (k & PAD_TRIANGLE) return;
        if ((k & PAD_CROSS) && count) {
            char full[512];
            if (snprintf(full, sizeof(full), "%s%s%s", path, names[sel],
                         isdir[sel] ? "/" : "") >= (int)sizeof(full)) continue;
            if (isdir[sel]) {
                strcpy(path, full);
                reload = 1;
            } else {
                FILE *f = fopen(full, "r");
                if (!f) continue;
                if (!fgets(key, sizeof(key), f)) key[0] = 0;
                fclose(f);
                key[strcspn(key, "\r\n \t")] = 0;
                if (key[0]) return;
            }
        }
    }
}

/* Copies the JSON string that follows "name": into answer. */
static int json_string(const char *name)
{
    const char *p = strstr(response, name);
    unsigned int n = 0;
    if (!p) return 0;
    p += strlen(name);
    while (*p == ' ' || *p == ':') p++;
    if (*p++ != '"') return 0;
    while (*p && *p != '"' && n < sizeof(answer) - 1) {
        char ch = *p++;
        if (ch == '\\' && *p) {
            ch = *p++;
            if (ch == 'n') ch = '\n';
            else if (ch == 't') ch = ' ';
            else if (ch == 'u') {
                unsigned int code = 0;
                sscanf(p, "%4x", &code);
                for (ch = 0; ch < 4 && *p; ch++) p++;
                if (code >= 0x800 && n < sizeof(answer) - 4) {
                    answer[n++] = 0xE0 | (code >> 12);
                    answer[n++] = 0x80 | (code >> 6 & 63);
                    ch = 0x80 | (code & 63);
                } else if (code >= 128) {
                    answer[n++] = 0xC0 | (code >> 6);
                    ch = 0x80 | (code & 63);
                } else ch = code;
            }
        }
        answer[n++] = ch;
    }
    answer[n] = 0;
    return 1;
}

static int answered;

/* Writes one chat turn as JSON, escaping the text. */
static int add_turn(char *out, const char *role, const char *text)
{
    int n = sprintf(out, "{\"role\":\"%s\",\"parts\":[{\"text\":\"", role);
    for (; *text; text++) {
        if (*text == '"' || *text == '\\') { out[n++] = '\\'; out[n++] = *text; }
        else if (*text == '\n') { out[n++] = '\\'; out[n++] = 'n'; }
        else out[n++] = (unsigned char)*text < 32 ? ' ' : *text;
    }
    return n + sprintf(out + n, "\"}]},");
}

/* Saves the last question and answer. Drops the oldest pair only when full. */
static void remember(void)
{
    static char turns[14000];
    int n = add_turn(turns, "user", question);
    n += add_turn(turns + n, "model", answer);
    while (strlen(history) + n >= sizeof(history)) {
        char *next = strstr(history + 1, "{\"role\":\"user\"");
        if (next) memmove(history, next, strlen(next) + 1);
        else history[0] = 0;
    }
    strcat(history, turns);
}

static const char *ask_model(struct in_addr ip, const char *model)
{
    struct sockaddr_in addr;
    WOLFSSL *ssl;
    int sock, n, total = 0, len = 0;
    static char err[64];

    len = sprintf(body, "{\"systemInstruction\":{\"parts\":[{\"text\":"
                  "\"Reply in the language of the user. Plain text, no markdown, under 150 words.\"}]},\"contents\":[%s", history);
    len += add_turn(body + len, "user", question);
    strcpy(body + len - 1, "]}");   /* replaces the last comma */
    snprintf(request, sizeof(request),
             "POST /v1beta/models/%s:generateContent HTTP/1.0\r\n"
             "Host: " HOST "\r\nConnection: close\r\nx-goog-api-key: %s\r\n"
             "Content-Type: application/json\r\nContent-Length: %d\r\n\r\n%s",
             model, key, (int)strlen(body), body);

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(443);
    addr.sin_addr = ip;
    sock = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return "No socket";
    if (lwip_connect(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        lwip_close(sock);
        return "Cannot connect";
    }
    ssl = wolfSSL_new(ctx);
    if (!ssl) { lwip_close(sock); return "SSL setup failed"; }
#ifdef HAVE_SNI
    wolfSSL_UseSNI(ssl, WOLFSSL_SNI_HOST_NAME, HOST, strlen(HOST));
#endif
    wolfSSL_check_domain_name(ssl, HOST);
    wolfSSL_SetIOReadCtx(ssl, &sock);
    wolfSSL_SetIOWriteCtx(ssl, &sock);
    response[0] = 0;
    if (wolfSSL_connect(ssl) != WOLFSSL_SUCCESS) {
        snprintf(err, sizeof(err), "Secure connection error %d at depth %d",
                 wolfSSL_get_error(ssl, 0), bad_depth);
    } else if (wolfSSL_write(ssl, request, strlen(request)) <= 0) {
        strcpy(err, "Send failed");
    } else {
        while (total < (int)sizeof(response) - 1 &&
               (n = wolfSSL_read(ssl, response + total, sizeof(response) - 1 - total)) > 0)
            total += n;
        response[total] = 0;
        strcpy(err, total ? "No readable answer" : "Server did not answer (timeout)");
    }
    wolfSSL_free(ssl);
    lwip_close(sock);
    if (json_string("\"text\"")) { answered = 1; return answer; }
    if (json_string("\"message\"")) return answer;
    return err;
}

/* Tries each light model until one answers. */
static const char *ask(struct in_addr ip)
{
    static const char *models[] = {"gemini-4-hydrogen", "gemini-3.5-flash-lite", "gemini-3.1-flash-lite",
                                   
                                   "gemini-2.5-flash-lite"};
    const char *result = "";
    int i;
    answered = 0;
    for (i = 0; i < 4 && !answered; i++) {
        ui_begin();
        bubble(question);
        text(60, 130, 0.6f, PURPLE, "Thinking...");
        text(60, 160, 0.42f, GREY, models[i]);
        ui_end();
        result = ask_model(ip, models[i]);
        if (answered) remember();
    }
    return result;
}

static void show(const char *reply)
{
    int first = 0, total = 0, draw = 1;
    for (;;) {
        unsigned int k;
        if (draw) {
            ui_begin();
            bubble(question);
            box(40, 112, 8, 20, PURPLE);
            total = wrap(reply, 60, 112, WHITE, first, 12);
            text(40, 408, 0.42f, GREY, "UP / DOWN scroll     X new message");
            ui_end();
            draw = 0;
        }
        k = pressed();
        int c = kbd_get(), last = total > 12 ? total - 12 : 0, old = first;
        if ((k & PAD_CROSS) || c == '\n' || c == '\r') return;
        if ((k & PAD_DOWN) || c == KEY_DOWN) first++;
        if ((k & PAD_UP) || c == KEY_UP) first--;
        if (c == KEY_PGDN) first += 10;
        if (c == KEY_PGUP) first -= 10;
        if (first > last) first = last;
        if (first < 0) first = 0;
        if (first != old) draw = 1;
    }
}

int main(void)
{
    struct ip4_addr ip, nm, gw;
    t_ip_info info;
    struct hostent *host;
    struct in_addr server;
    int i;

    SifInitRpc(0);
    init_scr();
    scr_printf("\nPS2 AI CHAT\n\n");
    scr_printf("[2] drivers\n");
    while (!SifIopReset("", 0)) {}
    while (!SifIopSync()) {}
    SifInitRpc(0);
    SifLoadFileInit();
    SifInitIopHeap();
    sbv_patch_enable_lmb();
    load("dev9", DEV9_irx, size_DEV9_irx);
    load("netman", NETMAN_irx, size_NETMAN_irx);
    load("smap", SMAP_irx, size_SMAP_irx);

    if (SifLoadModule("rom0:SIO2MAN", 0, NULL) < 0 ||
        SifLoadModule("rom0:PADMAN", 0, NULL) < 0) stop("pad drivers");
    SifLoadModule("rom0:MCMAN", 0, NULL);

    scr_printf("  USB\n");
    load("iomanX", IOMANX_irx, size_IOMANX_irx);
    load("fileXio", FILEXIO_irx, size_FILEXIO_irx);
    fileXioInit();
    load("bdm", BDM_irx, size_BDM_irx);
    load("bdmfs", BDMFS_irx, size_BDMFS_irx);
    load("usbd", USBD_irx, size_USBD_irx);
    load("usbmass", USBMASS_irx, size_USBMASS_irx);
    load("ps2kbd", PS2KBD_irx, size_PS2KBD_irx);
    PS2KbdInit();
    PS2KbdSetBlockingMode(PS2KBD_NONBLOCKING);
    for (i = 0; i < 10 && !key[0]; i++) { sleep(1); read_key(); }
    scr_printf(key[0] ? "  key.txt found\n" : "  key.txt not found\n");

    NetManInit();
    ip4_addr_set_zero(&ip);
    ip4_addr_set_zero(&nm);
    ip4_addr_set_zero(&gw);
    ps2ipInit(&ip, &nm, &gw);

    scr_printf("[3] cable\n");
    for (i = 0; NetManIoctl(NETMAN_NETIF_IOCTL_GET_LINK_STATUS, NULL, 0, NULL, 0)
                != NETMAN_NETIF_ETH_LINK_STATE_UP; i++) {
        if (i >= 15) stop("no link, check cable and router");
        sleep(1);
    }
    scr_printf("  OK\n[4] IP address (DHCP)\n");
    if (ps2ip_getconfig("sm0", &info) < 0) stop("cannot read network config");
    info.dhcp_enabled = 1;
    if (!ps2ip_setconfig(&info)) stop("cannot start DHCP");
    for (i = 0; ; i++) {
        sleep(1);
        ps2ip_getconfig("sm0", &info);
        if (info.dhcp_status == DHCP_STATE_BOUND) break;
        if (i >= 20) stop("router gave no IP address");
    }
    scr_printf("  OK %s\n[5] DNS\n", inet_ntoa(info.ipaddr));
    host = gethostbyname(HOST);
    if (!host) stop("cannot find the server name");
    memcpy(&server, host->h_addr_list[0], 4);

    wolfSSL_Init();
    ctx = wolfSSL_CTX_new(wolfTLSv1_2_client_method());
    if (!ctx) stop("SSL setup");
    if (wolfSSL_CTX_load_verify_buffer_ex(ctx, ROOTS_pem, size_ROOTS_pem,
            WOLFSSL_FILETYPE_PEM, 0, WOLFSSL_LOAD_FLAG_IGNORE_ERR) != WOLFSSL_SUCCESS)
        stop("cannot load certificates");
    wolfSSL_CTX_set_verify(ctx, WOLFSSL_VERIFY_NONE, note_cert);
    wolfSSL_CTX_SetIORecv(ctx, net_recv);
    wolfSSL_CTX_SetIOSend(ctx, net_send);

    padInit(0);
    if (!padPortOpen(0, 0, padbuf)) stop("controller in port 1");
    if (!key[0]) browse();
    ui_init();
    if (!key[0]) keyboard("Type your API key:", key, sizeof(key), 1);
    for (;;) {
        keyboard("Ask the AI:", question, sizeof(question), 0);
        show(ask(server));
    }
    return 0;
}
