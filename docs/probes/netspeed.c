/* Download speed of a Windows program: HTTP GET over plain TCP, received as games and launchers do it.
 * netspeed.exe <host> <port> <path> <seconds> [connections] [rcvbuf]
 * Build: x86_64-w64-mingw32-gcc -O2 -o netspeed.exe netspeed.c -lws2_32 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static SOCKET open_get(const char *host, const char *port, const char *path, int rcvbuf)
{
    struct addrinfo hints = { 0 }, *ai;
    char req[512];
    SOCKET s;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &ai)) return INVALID_SOCKET;
    s = WSASocketW(ai->ai_family, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
    if (rcvbuf) setsockopt(s, SOL_SOCKET, SO_RCVBUF, (char *)&rcvbuf, sizeof(rcvbuf));
    if (connect(s, ai->ai_addr, ai->ai_addrlen)) { printf("connect: %d\n", WSAGetLastError()); return INVALID_SOCKET; }
    snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n", path, host);
    send(s, req, strlen(req), 0);
    return s;
}

/* overlapped receives on a completion port */
static double run_iocp(char **v, int secs, int n, int rcvbuf)
{
    HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
    struct conn { OVERLAPPED ov; SOCKET s; char buf[65536]; } *c = calloc(n, sizeof(*c));
    ULONGLONG start, total = 0;
    int i, open = 0;
    for (i = 0; i < n; i++)
    {
        WSABUF b = { sizeof(c[i].buf), c[i].buf };
        DWORD flags = 0;
        if ((c[i].s = open_get(v[1], v[2], v[3], rcvbuf)) == INVALID_SOCKET) continue;
        CreateIoCompletionPort((HANDLE)c[i].s, port, i, 0);
        if (!WSARecv(c[i].s, &b, 1, NULL, &flags, &c[i].ov, NULL) || WSAGetLastError() == WSA_IO_PENDING) open++;
    }
    start = GetTickCount64();
    while (open && GetTickCount64() - start < secs * 1000)
    {
        DWORD got = 0, flags = 0; ULONG_PTR key; OVERLAPPED *ov = NULL;
        BOOL ok = GetQueuedCompletionStatus(port, &got, &key, &ov, 1000);
        WSABUF b;
        if (!ov) continue;
        if (!ok || !got) { open--; continue; }
        total += got; b.len = sizeof(c[key].buf); b.buf = c[key].buf;
        if (WSARecv(c[key].s, &b, 1, NULL, &flags, &c[key].ov, NULL) && WSAGetLastError() != WSA_IO_PENDING) open--;
    }
    start = GetTickCount64() - start;
    for (i = 0; i < n; i++) closesocket(c[i].s);
    return total / 1024.0 / (start ? start / 1000.0 : 1);
}

/* non-blocking sockets and select() */
static double run_select(char **v, int secs, int n, int rcvbuf)
{
    static char buf[65536];
    SOCKET s[64];
    ULONGLONG start, total = 0;
    int i, open = 0;
    u_long one = 1;
    for (i = 0; i < n; i++)
    {
        if ((s[i] = open_get(v[1], v[2], v[3], rcvbuf)) == INVALID_SOCKET) continue;
        ioctlsocket(s[i], FIONBIO, &one); open++;
    }
    start = GetTickCount64();
    while (open && GetTickCount64() - start < secs * 1000)
    {
        struct timeval tv = { 1, 0 };
        fd_set set;
        FD_ZERO(&set);
        for (i = 0; i < n; i++) if (s[i] != INVALID_SOCKET) FD_SET(s[i], &set);
        if (select(0, &set, NULL, NULL, &tv) <= 0) continue;
        for (i = 0; i < n; i++)
        {
            int got;
            if (s[i] == INVALID_SOCKET || !FD_ISSET(s[i], &set)) continue;
            got = recv(s[i], buf, sizeof(buf), 0);
            if (got > 0) total += got;
            else if (!got || WSAGetLastError() != WSAEWOULDBLOCK) { closesocket(s[i]); s[i] = INVALID_SOCKET; open--; }
        }
    }
    start = GetTickCount64() - start;
    for (i = 0; i < n; i++) if (s[i] != INVALID_SOCKET) closesocket(s[i]);
    return total / 1024.0 / (start ? start / 1000.0 : 1);
}

int main(int argc, char **argv)
{
    WSADATA wsa;
    int secs, n, rcvbuf, val = 0, len = sizeof(val);
    SOCKET s;
    if (argc < 5) return printf("netspeed.exe <host> <port> <path> <seconds> [connections] [rcvbuf]\n"), 2;
    secs = atoi(argv[4]); n = argc > 5 ? atoi(argv[5]) : 1; rcvbuf = argc > 6 ? atoi(argv[6]) : 0;
    if (n > 64) n = 64;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    s = socket(AF_INET, SOCK_STREAM, 0);
    getsockopt(s, SOL_SOCKET, SO_RCVBUF, (char *)&val, &len);
    closesocket(s);
    printf("default SO_RCVBUF %d, connections %d, set to %d\n", val, n, rcvbuf);
    printf("completion port: %8.0f KB/s\n", run_iocp(argv, secs, n, rcvbuf));
    printf("select:          %8.0f KB/s\n", run_select(argv, secs, n, rcvbuf));
    return 0;
}
