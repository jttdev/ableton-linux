/* efdprobe.c — replicate nanomsg's Windows eventfd (efd_win.c) pattern and
 * test whether select() sees the signal under Wine.
 *
 * nanomsg builds its efd as a loopback TCP socketpair: listen on
 * 127.0.0.1:0, connect, accept. signal = send 1 byte on w; wait = select
 * readability on r. Live's extension manager polls this at ~60 Hz with
 * select(timeout=0); if Wine never reports the buffered byte as readable,
 * Live never learns the extension host connected (control channel handshake
 * hang). This probe distinguishes that defect from higher-level causes.
 *
 * Build: x86_64-w64-mingw32-gcc -o efdprobe.exe efdprobe.c -lws2_32
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>

static int fail(const char *what) {
    printf("FAIL %s err=%d\n", what, WSAGetLastError());
    fflush(stdout);
    return 1;
}

int main(void) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa)) return fail("WSAStartup");

    /* --- socketpair via loopback listener, as nanomsg efd_win.c does --- */
    SOCKET lst = socket(AF_INET, SOCK_STREAM, 0);
    if (lst == INVALID_SOCKET) return fail("socket(listener)");
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    BOOL one = 1;
    setsockopt(lst, SOL_SOCKET, SO_REUSEADDR, (char *)&one, sizeof(one));
    if (bind(lst, (struct sockaddr *)&addr, sizeof(addr))) return fail("bind");
    int alen = sizeof(addr);
    if (getsockname(lst, (struct sockaddr *)&addr, &alen)) return fail("getsockname");
    if (listen(lst, 1)) return fail("listen");

    SOCKET w = socket(AF_INET, SOCK_STREAM, 0);
    if (w == INVALID_SOCKET) return fail("socket(w)");
    setsockopt(w, IPPROTO_TCP, TCP_NODELAY, (char *)&one, sizeof(one));
    if (connect(w, (struct sockaddr *)&addr, sizeof(addr))) return fail("connect");
    SOCKET r = accept(lst, NULL, NULL);
    if (r == INVALID_SOCKET) return fail("accept");
    closesocket(lst);
    printf("socketpair up: w=%u r=%u port=%d\n", (unsigned)w, (unsigned)r, ntohs(addr.sin_port));
    fflush(stdout);

    /* --- test 1: signal, then poll with select(timeout=0) like Live --- */
    char b = 1;
    if (send(w, &b, 1, 0) != 1) return fail("send");
    printf("signal sent (1 byte)\n");
    fflush(stdout);

    int i, ready = 0;
    for (i = 0; i < 120; i++) { /* 120 x 17ms ~ 2s of Live-style ticks */
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(r, &rf);
        struct timeval tv = {0, 0};
        int rc = select(0, &rf, NULL, NULL, &tv);
        if (rc == SOCKET_ERROR) return fail("select(0)");
        if (rc > 0 && FD_ISSET(r, &rf)) { ready = 1; break; }
        Sleep(17);
    }
    printf("TEST1 select(timeout=0) after %d ticks: %s\n", i, ready ? "READABLE" : "NEVER READABLE");
    fflush(stdout);

    if (ready) {
        char buf[8];
        int n = recv(r, buf, sizeof(buf), 0);
        printf("drained %d byte(s)\n", n);
    }

    /* --- test 2: blocking select with timeout, signal from other thread --- */
    if (send(w, &b, 1, 0) != 1) return fail("send2");
    fd_set rf2;
    FD_ZERO(&rf2);
    FD_SET(r, &rf2);
    struct timeval tv2 = {2, 0};
    int rc2 = select(0, &rf2, NULL, NULL, &tv2);
    printf("TEST2 blocking select(2s) with pre-buffered byte: rc=%d %s\n", rc2,
           rc2 > 0 ? "READABLE" : "TIMEOUT/NOT-READABLE");
    fflush(stdout);

    /* --- test 3: ioctlsocket FIONREAD view of buffered data --- */
    u_long avail = 0;
    ioctlsocket(r, FIONREAD, &avail);
    printf("TEST3 FIONREAD on r: %lu bytes buffered\n", avail);
    fflush(stdout);

    printf("DONE\n");
    return 0;
}
