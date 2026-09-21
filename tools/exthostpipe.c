/* exthostpipe.c — probe Live's extension-host control pipe.
 *
 * Opens \\.\pipe\exthost-ctrl-ipc-channel, dumps GetNamedPipeInfo /
 * GetNamedPipeHandleState (reveals message vs byte mode as created by Live),
 * then performs the nanomsg SP handshake with fully synchronous I/O:
 * write 8-byte SP header, read peer header, then poll for the first control
 * frame. Distinguishes "Live never receives client data" from "overlapped
 * client I/O broken" — node/libuv and nanomsg clients use overlapped I/O,
 * this probe uses none.
 *
 * Build (see CLAUDE.md): x86_64-w64-mingw32-gcc -nostdlib -Wl,--subsystem,console \
 *   -Wl,-e,mainCRTStartup -o exthostpipe.exe exthostpipe.c -lkernel32
 */
#include <windows.h>

static HANDLE out;

static void wr(const char *s) {
    DWORD n = 0, len = 0;
    while (s[len]) len++;
    WriteFile(out, s, len, &n, NULL);
}

static void wrhex(const unsigned char *b, DWORD len) {
    static const char hexd[] = "0123456789abcdef";
    char buf[3];
    DWORD i;
    for (i = 0; i < len; i++) {
        DWORD n;
        buf[0] = hexd[b[i] >> 4]; buf[1] = hexd[b[i] & 15]; buf[2] = ' ';
        WriteFile(out, buf, 3, &n, NULL);
    }
    wr("\r\n");
}

static void wrnum(const char *label, DWORD v) {
    char buf[16];
    int i = 15;
    wr(label);
    buf[i--] = 0;
    if (!v) buf[i--] = '0';
    while (v) { buf[i--] = '0' + (v % 10); v /= 10; }
    wr(buf + i + 1);
    wr("\r\n");
}

int mainCRTStartup(void) {
    out = GetStdHandle(STD_OUTPUT_HANDLE);

    HANDLE h = CreateFileA("\\\\.\\pipe\\exthost-ctrl-ipc-channel",
                           GENERIC_READ | GENERIC_WRITE, 0, NULL,
                           OPEN_EXISTING, 0 /* no FILE_FLAG_OVERLAPPED */, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        wrnum("OPEN FAILED err=", GetLastError());
        ExitProcess(1);
    }
    wr("OPENED (synchronous handle)\r\n");

    DWORD flags = 0, outsz = 0, insz = 0, inst = 0;
    if (GetNamedPipeInfo(h, &flags, &outsz, &insz, &inst)) {
        wrnum("PIPE flags=", flags);          /* 4 = PIPE_TYPE_MESSAGE, 1 = server end */
        wrnum("PIPE outbuf=", outsz);
        wrnum("PIPE inbuf=", insz);
        wrnum("PIPE maxinst=", inst);
    } else {
        wrnum("GetNamedPipeInfo FAILED err=", GetLastError());
    }
    DWORD state = 0, curinst = 0;
    if (GetNamedPipeHandleStateA(h, &state, &curinst, NULL, NULL, NULL, 0)) {
        wrnum("HANDLE readmode|wait=", state); /* 2 = PIPE_READMODE_MESSAGE */
        wrnum("HANDLE curinst=", curinst);
    }

    /* nanomsg SP header, PAIR protocol */
    unsigned char hdr[8] = { 0x00, 'S', 'P', 0x00, 0x00, 0x10, 0x00, 0x00 };
    DWORD n = 0;
    if (!WriteFile(h, hdr, 8, &n, NULL)) {
        wrnum("HDR WRITE FAILED err=", GetLastError());
        ExitProcess(1);
    }
    wrnum("HDR WRITTEN bytes=", n);

    unsigned char buf[64];
    n = 0;
    if (!ReadFile(h, buf, 8, &n, NULL)) {
        wrnum("HDR READ FAILED err=", GetLastError());
        ExitProcess(1);
    }
    wr("PEER HDR: ");
    wrhex(buf, n);

    /* Wait up to 20s for a first control frame from Live. */
    DWORD waited = 0;
    while (waited < 20000) {
        DWORD avail = 0;
        if (!PeekNamedPipe(h, NULL, 0, NULL, &avail, NULL)) {
            wrnum("PEEK FAILED err=", GetLastError());
            break;
        }
        if (avail) {
            n = 0;
            if (ReadFile(h, buf, avail > 64 ? 64 : avail, &n, NULL)) {
                wr("FRAME: ");
                wrhex(buf, n);
            }
            /* keep looping — dump whatever else arrives */
        }
        Sleep(200);
        waited += 200;
    }
    wr("DONE (20s window elapsed)\r\n");
    CloseHandle(h);
    ExitProcess(0);
    return 0;
}
