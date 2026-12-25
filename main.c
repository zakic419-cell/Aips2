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
#include <wolfssl/options.h>
#include <wolfssl/ssl.h>

#define HOST "generativelanguage.googleapis.com"

extern unsigned char DEV9_irx[], NETMAN_irx[], SMAP_irx[];
extern unsigned int size_DEV9_irx, size_NETMAN_irx, size_SMAP_irx;

static void stop(const char *why)
{
    scr_printf("\nFAILED: %s\nTake a photo of this screen.\n", why);
    SleepThread();
}

/* Runs before the IOP reset, while the launcher's USB driver is still loaded.
   The key itself is never printed. */
static int key_length(void)
{
    char key[256] = {0};
    FILE *f = fopen("mass:key.txt", "r");
    if (!f) f = fopen("key.txt", "r");
    if (!f) return -1;
    if (!fgets(key, sizeof(key), f)) key[0] = 0;
    fclose(f);
    return (int)strcspn(key, "\r\n \t");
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
    int n = lwip_recv(*(int *)ctx, buf, size, 0);
    (void)ssl;
    return n > 0 ? n : WOLFSSL_CBIO_ERR_CONN_CLOSE;
}

static int net_send(WOLFSSL *ssl, char *buf, int size, void *ctx)
{
    int n = lwip_send(*(int *)ctx, buf, size, 0);
    (void)ssl;
    return n > 0 ? n : WOLFSSL_CBIO_ERR_CONN_CLOSE;
}

/* Test only: the server certificate is NOT checked and no key is sent.
   Certificate checking has to be added before the key goes over this. */
static void https_test(int sock)
{
    static const char req[] =
        "GET / HTTP/1.1\r\nHost: " HOST "\r\nConnection: close\r\n\r\n";
    char reply[128] = {0};
    WOLFSSL_CTX *ctx;
    WOLFSSL *ssl;

    scr_printf("[7] HTTPS handshake\n");
    wolfSSL_Init();
    ctx = wolfSSL_CTX_new(wolfTLSv1_2_client_method());
    if (!ctx) stop("SSL setup");
    wolfSSL_CTX_set_verify(ctx, WOLFSSL_VERIFY_NONE, NULL);
    wolfSSL_CTX_SetIORecv(ctx, net_recv);
    wolfSSL_CTX_SetIOSend(ctx, net_send);
    ssl = wolfSSL_new(ctx);
    if (!ssl) stop("SSL session (maybe random numbers)");
#ifdef HAVE_SNI
    wolfSSL_UseSNI(ssl, WOLFSSL_SNI_HOST_NAME, HOST, strlen(HOST));
#endif
    wolfSSL_SetIOReadCtx(ssl, &sock);
    wolfSSL_SetIOWriteCtx(ssl, &sock);
    if (wolfSSL_connect(ssl) != WOLFSSL_SUCCESS) {
        scr_printf("  SSL error %d\n", wolfSSL_get_error(ssl, 0));
        stop("handshake");
    }
    scr_printf("  OK\n[8] server reply\n");
    if (wolfSSL_write(ssl, req, strlen(req)) <= 0) stop("send");
    if (wolfSSL_read(ssl, reply, sizeof(reply) - 1) <= 0) stop("no reply");
    reply[strcspn(reply, "\r\n")] = 0;
    scr_printf("  %s\n", reply);
    wolfSSL_free(ssl);
    wolfSSL_CTX_free(ctx);
}

int main(void)
{
    struct ip4_addr ip, nm, gw;
    t_ip_info info;
    struct hostent *host;
    struct sockaddr_in addr;
    int i, len, sock;

    SifInitRpc(0);
    init_scr();
    scr_printf("\nPS2 NETWORK TEST\n\n[1] key.txt\n");
    len = key_length();
    if (len > 0) scr_printf("  OK, %d characters\n", len);
    else scr_printf("  not found or empty (continuing)\n");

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
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(443);
    memcpy(&addr.sin_addr, host->h_addr_list[0], 4);
    scr_printf("  OK %s\n[6] connect to port 443\n", inet_ntoa(addr.sin_addr));
    sock = lwip_socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) stop("no socket");
    if (lwip_connect(sock, (struct sockaddr *)&addr, sizeof(addr)) < 0)
        stop("cannot connect");
    scr_printf("  OK\n");
    https_test(sock);
    lwip_close(sock);

    scr_printf("\nALL TESTS DONE.\n");
    SleepThread();
    return 0;
}
