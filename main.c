#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <ctype.h>
#include <unistd.h>
#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <iopcontrol.h>
#include <iopheap.h>
#include <sbv_patches.h>
#include <ps2sdkapi.h>
#include <netman.h>
#include <ps2ip.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <libpad.h>
#include <debug.h>
#include <wolfssl/options.h>
#include <wolfssl/ssl.h>

#define HOST "generativelanguage.googleapis.com"
#define MODEL "gemini-2.5-flash-lite"
#define CSR (*(volatile u64 *)0x12001000)

extern unsigned char iomanX_irx[], fileXio_irx[], usbd_irx[], bdm_irx[], bdmfs_fatfs_irx[], usbmass_bd_irx[];
extern unsigned int size_iomanX_irx, size_fileXio_irx, size_usbd_irx, size_bdm_irx, size_bdmfs_fatfs_irx, size_usbmass_bd_irx;
#define LOAD(m) SifExecModuleBuffer(m##_irx, size_##m##_irx, 0, NULL, NULL)

extern unsigned char ps2dev9_irx[], netman_irx[], smap_irx[];
extern unsigned int size_ps2dev9_irx, size_netman_irx, size_smap_irx;

static const char *keys[5] = {"abcdefghij", "klmnopqrst", "uvwxyz0123", "456789.,?!", "-_'():;+=/"};
static char padBuf[256] __attribute__((aligned(64)));
static char reply[16384], out[900];

static void vsync(void) { CSR = 8; while (!(CSR & 8)); }

/* colours are 0xBBGGRR */
#define BG    0x301808
#define WHITE 0xF0F0F0
#define GREY  0xA09080
#define GOLD  0x20C0FF

static void line(u32 color, const char *s)
{
    scr_setfontcolor(color);
    scr_printf("      %s\n", s);
}

static void screen(const char *title)
{
    scr_setbgcolor(BG);
    scr_clear();
    scr_printf("\n\n");
    line(GOLD, "PS2 AI CHAT");
    line(GREY, "----------------------------------------------");
    line(WHITE, title);
    scr_printf("\n");
}

static u32 button(void)
{
    static u32 old;
    struct padButtonStatus st;
    for (;;) {
        int s = (vsync(), padGetState(0, 0));
        if ((s != PAD_STATE_STABLE && s != PAD_STATE_FINDCTP1) || !padRead(0, 0, &st)) continue;
        u32 now = 0xffff ^ st.btns, hit = now & ~old;
        old = now;
        if (hit) return hit;
    }
}

static void keyboard(const char *title, char *text, int max)
{
    static int cx, cy, shift;
    int len = 0;
    text[0] = 0;
    for (;;) {
        screen(title);
        scr_setfontcolor(GOLD);
        scr_printf("      > %s_\n\n", text);
        for (int y = 0; y < 5; y++) {
            scr_printf("          ");
            for (int x = 0; x < 10; x++) {
                char c = shift ? toupper((int)keys[y][x]) : keys[y][x];
                int sel = x == cx && y == cy;
                scr_setbgcolor(sel ? GOLD : BG);
                scr_setfontcolor(sel ? BG : WHITE);
                scr_printf(" %c ", c);
                scr_setbgcolor(BG);
                scr_printf(" ");
            }
            scr_printf("\n\n");
        }
        line(GREY, "X  type        Square  delete    L1  ABC/abc");
        line(GREY, "Triangle  space                  Start  OK");
        u32 b = button();
        if (b & PAD_LEFT)  cx = (cx + 9) % 10;
        if (b & PAD_RIGHT) cx = (cx + 1) % 10;
        if (b & PAD_UP)    cy = (cy + 4) % 5;
        if (b & PAD_DOWN)  cy = (cy + 1) % 5;
        if (b & PAD_L1)    shift = !shift;
        if ((b & (PAD_CROSS | PAD_TRIANGLE)) && len < max) {
            char c = shift ? toupper((int)keys[cy][cx]) : keys[cy][cx];
            text[len++] = (b & PAD_TRIANGLE) ? ' ' : c;
            text[len] = 0;
        }
        if ((b & PAD_SQUARE) && len) text[--len] = 0;
        if ((b & PAD_START) && len) return;
    }
}

/* the file holds only the key, on one line */
static int load_key(const char *path, char *key)
{
    char data[512];
    FILE *f = fopen(path, "rb");
    int n = 0, len;
    if (!f) return 0;
    len = fread(data, 1, sizeof(data) - 1, f);
    fclose(f);
    data[len] = 0;
    char *p = data;
    if (!strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;
    while (isspace((unsigned char)*p)) p++;
    while (n < 128 && p[n] > ' ' && p[n] < 127) { key[n] = p[n]; n++; }
    key[n] = 0;
    return n >= 20 && (!p[n] || isspace((unsigned char)p[n]));
}

/* returns 1 if a key was read from USB, 0 to type it by hand */
static int pick_key(char *key)
{
    static char names[10][64];
    char path[80];
    const char *note = "";
    int sel = 0;
    for (;;) {
        DIR *d = NULL;
        struct dirent *e;
        int count = 0;
        screen("Looking for your USB drive...");
        for (int i = 0; i < 5 && !(d = opendir("mass:/")); i++) sleep(1);
        while (d && count < 10 && (e = readdir(d))) {
            int len = strlen(e->d_name);
            if (len > 4 && len < 64 && !strcasecmp(e->d_name + len - 4, ".txt"))
                strcpy(names[count++], e->d_name);
        }
        if (d) closedir(d);
        if (sel >= count) sel = 0;
        for (;;) {
            screen("Choose your API key file");
            for (int i = 0; i < count; i++) {
                scr_printf("      ");
                scr_setbgcolor(i == sel ? GOLD : BG);
                scr_setfontcolor(i == sel ? BG : WHITE);
                scr_printf(" %s ", names[i]);
                scr_setbgcolor(BG);
                scr_printf("\n");
            }
            if (!count) line(WHITE, "No .txt file found on the USB drive.");
            scr_printf("\n");
            line(GOLD, note);
            line(GREY, "X  open    Square  search again    Triangle  type key");
            u32 b = button();
            if (b & PAD_TRIANGLE) return 0;
            if (b & PAD_SQUARE) { note = ""; break; }
            if ((b & PAD_UP) && count)   sel = (sel + count - 1) % count;
            if ((b & PAD_DOWN) && count) sel = (sel + 1) % count;
            if ((b & PAD_CROSS) && count) {
                snprintf(path, sizeof(path), "mass:/%s", names[sel]);
                if (load_key(path, key)) return 1;
                note = "No key found in that file.";
            }
        }
    }
}

static int network(void)
{
    ip4_addr_t zero;
    t_ip_info info;

    SifExecModuleBuffer(ps2dev9_irx, size_ps2dev9_irx, 0, NULL, NULL);
    SifExecModuleBuffer(netman_irx, size_netman_irx, 0, NULL, NULL);
    SifExecModuleBuffer(smap_irx, size_smap_irx, 0, NULL, NULL);
    NetManInit();
    ip4_addr_set_zero(&zero);
    ps2ipInit(&zero, &zero, &zero);
    if (ps2ip_getconfig("sm0", &info) < 0) return 0;
    info.dhcp_enabled = 1;
    ps2ip_setconfig(&info);
    for (int i = 0; i < 30; i++) {          /* wait up to 30 seconds */
        sleep(1);
        ps2ip_getconfig("sm0", &info);
        if (info.dhcp_status == DHCP_STATE_BOUND) return 1;
    }
    return 0;
}

/* copy the JSON string that follows "name": into out */
static int field(const char *name)
{
    char *p = strstr(reply, name);
    int n = 0;
    if (!p || !(p = strchr(p + strlen(name), '"'))) return 0;
    for (p++; *p && *p != '"' && n < (int)sizeof(out) - 1; p++) {
        char c = *p;
        if (c == '\\' && p[1]) {
            c = *++p;
            if (c == 'n') c = '\n';
            else if (c == 'u' && strlen(p) > 4) { c = '?'; p += 4; }
        }
        out[n++] = c;
    }
    out[n] = 0;
    return 1;
}

static void json_escape(const char *src, char *dst, size_t max)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 2 < max; i++) {
        char c = src[i];
        if (c == '"' || c == '\\') {
            dst[j++] = '\\';
            dst[j++] = c;
        } else if ((unsigned char)c >= 0x20) {
            dst[j++] = c;
        }
    }
    dst[j] = 0;
}

static const char *ask(WOLFSSL_CTX *ctx, const char *key, const char *question)
{
    static char escaped[410], body[600], req[1024];
    struct sockaddr_in addr;
    struct hostent *host = lwip_gethostbyname(HOST);
    int fd, n, total = 0;

    if (!host) return "DNS failed. Check the router.";
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(443);
    memcpy(&addr.sin_addr, host->h_addr_list[0], 4);
    fd = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0 || lwip_connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        if (fd >= 0) lwip_close(fd);
        return "Cannot connect.";
    }
    WOLFSSL *ssl = wolfSSL_new(ctx);
    wolfSSL_set_fd(ssl, fd);
#ifdef HAVE_SNI
    wolfSSL_UseSNI(ssl, WOLFSSL_SNI_HOST_NAME, HOST, strlen(HOST));
#endif
    json_escape(question, escaped, sizeof(escaped));
    snprintf(body, sizeof(body), "{\"contents\":[{\"parts\":[{\"text\":"
             "\"Answer in under 80 words, plain ASCII. %s\"}]}]}", escaped);
    snprintf(req, sizeof(req), "POST /v1beta/models/" MODEL ":generateContent HTTP/1.1\r\n"
             "Host: " HOST "\r\nx-goog-api-key: %s\r\nContent-Type: application/json\r\n"
             "Connection: close\r\nContent-Length: %d\r\n\r\n%s", key, (int)strlen(body), body);

    reply[0] = 0;
    if (wolfSSL_connect(ssl) == WOLFSSL_SUCCESS && wolfSSL_write(ssl, req, strlen(req)) > 0) {
        while (total < (int)sizeof(reply) - 1 &&
               (n = wolfSSL_read(ssl, reply + total, sizeof(reply) - 1 - total)) > 0)
            total += n;
        reply[total] = 0;
    }
    wolfSSL_free(ssl);
    lwip_close(fd);

    if (!total) return "Secure connection failed.";
    if (field("\"text\":") || field("\"message\":")) return out;
    return "Could not read the answer.";
}

int main(void)
{
    static char key[129], question[201];

    SifInitRpc(0);
    while (!SifIopReset("", 0));
    while (!SifIopSync());
    SifInitRpc(0);
    SifLoadFileInit();
    SifInitIopHeap();
    sbv_patch_enable_lmb();
    init_scr();

    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0);
    padPortOpen(0, 0, padBuf);

    LOAD(iomanX);
    LOAD(fileXio);
    LOAD(usbd);
    LOAD(bdm);
    LOAD(bdmfs_fatfs);
    LOAD(usbmass_bd);

    scr_setCursor(0);
    screen("Starting network...");
    if (!network()) {
        line(GOLD, "No network. Check cable and router, then restart.");
        SleepThread();
    }
    wolfSSL_Init();
    WOLFSSL_CTX *ctx = wolfSSL_CTX_new(wolfTLSv1_2_client_method());
    if (!ctx) { line(GOLD, "TLS failed to start."); SleepThread(); }
    wolfSSL_CTX_set_verify(ctx, WOLFSSL_VERIFY_NONE, NULL);   /* no certificate check */

    if (!pick_key(key))
        keyboard("Type your Gemini API key", key, 128);
    for (;;) {
        keyboard("Ask the AI", question, 200);
        screen("Thinking...");
        const char *answer = ask(ctx, key, question);
        screen("Answer");
        scr_setfontcolor(WHITE);
        scr_printf("%s\n\n", answer);
        line(GREY, "Press X to ask again");
        while (!(button() & PAD_CROSS));
    }
}
