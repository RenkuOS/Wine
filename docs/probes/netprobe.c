/* netprobe: the network tables a Windows program sees under Wine on RenkuOS
 * (patches 37 to 40).
 *
 * 1. GetAdaptersAddresses: the size query, then the call made with that size,
 *    must succeed; each adapter once, at least one Up, a non-loopback adapter
 *    with a type, an MTU and a hardware address. The adapters are printed, to
 *    compare with ifconfig.
 * 2. A listen / connect / accept pair on 127.0.0.1, then
 *    GetExtendedTcpTable(TCP_TABLE_OWNER_PID_ALL): as on Windows, the listener
 *    is LISTEN with remote 0.0.0.0:0, both ends of the connection are
 *    ESTABLISHED, and all three are owned by this process.
 *
 * Build: x86_64-w64-mingw32-gcc -O1 -Wall -o netprobe.exe netprobe.c -liphlpapi -lws2_32
 * Run:   wine netprobe.exe
 * Exit status: the number of failed checks.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

static const char *state_name(DWORD s)
{
    switch (s) {
    case MIB_TCP_STATE_CLOSED: return "CLOSED";
    case MIB_TCP_STATE_LISTEN: return "LISTEN";
    case MIB_TCP_STATE_SYN_SENT: return "SYN_SENT";
    case MIB_TCP_STATE_SYN_RCVD: return "SYN_RCVD";
    case MIB_TCP_STATE_ESTAB: return "ESTABLISHED";
    case MIB_TCP_STATE_FIN_WAIT1: return "FIN_WAIT1";
    case MIB_TCP_STATE_FIN_WAIT2: return "FIN_WAIT2";
    case MIB_TCP_STATE_CLOSE_WAIT: return "CLOSE_WAIT";
    case MIB_TCP_STATE_CLOSING: return "CLOSING";
    case MIB_TCP_STATE_LAST_ACK: return "LAST_ACK";
    case MIB_TCP_STATE_TIME_WAIT: return "TIME_WAIT";
    default: return "?";
    }
}

static void adapters(void)
{
    ULONG flags = GAA_FLAG_INCLUDE_PREFIX | GAA_FLAG_INCLUDE_GATEWAYS, size = 0, ret;
    IP_ADAPTER_ADDRESSES *list, *a, *b;
    int duplicate = 0, up = 0, physical = 0;

    ret = GetAdaptersAddresses(AF_UNSPEC, flags, NULL, NULL, &size);
    printf("INFO GetAdaptersAddresses size query: %lu, size %lu\n", ret, size);
    check(ret == ERROR_BUFFER_OVERFLOW && size, "GetAdaptersAddresses size query");
    if (ret != ERROR_BUFFER_OVERFLOW || !size) return;
    list = malloc(size);
    ret = GetAdaptersAddresses(AF_UNSPEC, flags, NULL, list, &size);
    printf("INFO GetAdaptersAddresses: %lu\n", ret);
    check(ret == ERROR_SUCCESS, "GetAdaptersAddresses with the size it asked for");
    if (ret) { free(list); return; }

    for (a = list; a; a = a->Next) {
        IP_ADAPTER_UNICAST_ADDRESS *u;
        IP_ADAPTER_GATEWAY_ADDRESS *g;
        ULONG i;

        printf("INFO if %lu type %lu oper %d mtu %lu name %s desc %ls\n", a->IfIndex, a->IfType,
               a->OperStatus, a->Mtu, a->AdapterName, a->Description);
        printf("INFO     mac");
        for (i = 0; i < a->PhysicalAddressLength; i++) printf("%s%02x", i ? ":" : " ", a->PhysicalAddress[i]);
        printf("%s\n", a->PhysicalAddressLength ? "" : " (none)");
        for (u = a->FirstUnicastAddress; u; u = u->Next) {
            char buf[64];
            DWORD len = sizeof(buf);
            WSAAddressToStringA(u->Address.lpSockaddr, u->Address.iSockaddrLength, NULL, buf, &len);
            printf("INFO     unicast %s\n", buf);
        }
        for (g = a->FirstGatewayAddress; g; g = g->Next) {
            char buf[64];
            DWORD len = sizeof(buf);
            WSAAddressToStringA(g->Address.lpSockaddr, g->Address.iSockaddrLength, NULL, buf, &len);
            printf("INFO     gateway %s\n", buf);
        }

        for (b = a->Next; b; b = b->Next)
            if (b->IfIndex == a->IfIndex) duplicate = 1;
        if (a->OperStatus == IfOperStatusUp) up = 1;
        if (a->IfType != IF_TYPE_SOFTWARE_LOOPBACK && a->IfType != IF_TYPE_OTHER &&
            a->Mtu && a->PhysicalAddressLength)
            physical = 1;
    }
    check(!duplicate, "each adapter listed once");
    check(up, "an adapter is Up");
    check(physical, "a network adapter has a type, an MTU and a hardware address");
    free(list);
}

static void tcp_table(USHORT lport, USHORT cport)
{
    DWORD size = 0, ret, i, pid = GetCurrentProcessId();
    MIB_TCPTABLE_OWNER_PID *t;
    int listener = 0, client = 0, server = 0;

    ret = GetExtendedTcpTable(NULL, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
    check(ret == ERROR_INSUFFICIENT_BUFFER && size, "GetExtendedTcpTable size query");
    if (ret != ERROR_INSUFFICIENT_BUFFER || !size) return;
    t = malloc(size);
    ret = GetExtendedTcpTable(t, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0);
    check(ret == ERROR_SUCCESS, "GetExtendedTcpTable");
    if (ret) { free(t); return; }

    for (i = 0; i < t->dwNumEntries; i++) {
        MIB_TCPROW_OWNER_PID *r = &t->table[i];
        struct in_addr la = { .s_addr = r->dwLocalAddr }, ra = { .s_addr = r->dwRemoteAddr };
        USHORT lp = ntohs((USHORT)r->dwLocalPort), rp = ntohs((USHORT)r->dwRemotePort);
        char ls[32], rs[32];

        if (lp != lport && lp != cport) continue;
        strcpy(ls, inet_ntoa(la));
        strcpy(rs, inet_ntoa(ra));
        printf("INFO   %-11s %s:%u -> %s:%u pid %lu%s\n", state_name(r->dwState), ls, lp, rs, rp,
               r->dwOwningPid, r->dwOwningPid == pid ? " (us)" : "");
        if (r->dwOwningPid != pid) continue;
        if (lp == lport && !rp && r->dwState == MIB_TCP_STATE_LISTEN) listener = 1;
        if (lp == cport && rp == lport && r->dwState == MIB_TCP_STATE_ESTAB) client = 1;
        if (lp == lport && rp == cport && r->dwState == MIB_TCP_STATE_ESTAB) server = 1;
    }
    check(listener, "the listener: LISTEN, owned by us");
    check(client, "the connecting end: ESTABLISHED, owned by us");
    check(server, "the accepted end: ESTABLISHED, owned by us");
    free(t);
}

int main(void)
{
    WSADATA wsa;
    SOCKET l, c, s;
    struct sockaddr_in a = { .sin_family = AF_INET };
    int len = sizeof(a);
    USHORT lport, cport;

    setvbuf(stdout, NULL, _IONBF, 0);
    adapters();

    WSAStartup(MAKEWORD(2, 2), &wsa);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (bind(l, (struct sockaddr *)&a, sizeof(a)) || listen(l, 4)) {
        printf("FAIL bind/listen: %d\n", WSAGetLastError());
        return failures + 1;
    }
    getsockname(l, (struct sockaddr *)&a, &len);
    lport = ntohs(a.sin_port);

    c = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (connect(c, (struct sockaddr *)&a, sizeof(a))) {
        printf("FAIL connect: %d\n", WSAGetLastError());
        return failures + 1;
    }
    s = accept(l, NULL, NULL);
    len = sizeof(a);
    getsockname(c, (struct sockaddr *)&a, &len);
    cport = ntohs(a.sin_port);

    printf("INFO TCP table, listener port %u, client port %u, our pid %lu\n", lport, cport, GetCurrentProcessId());
    tcp_table(lport, cport);

    closesocket(s);
    closesocket(c);
    closesocket(l);
    WSACleanup();
    printf("%d failed\n", failures);
    return failures;
}
