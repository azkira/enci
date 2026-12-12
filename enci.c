/*
 * enci - minimal TCP connect/listen utility with stdio relay.
 *
 * Clean-room implementation using only documented Win32/Winsock APIs.
 * No packing, no obfuscation: build it yourself, hash it, allowlist it.
 *
 * Usage:
 *   enci [options] <host> <port>     connect to host:port
 *   enci [options] -l -p <port>      listen on port
 *
 * Options:
 *   -l          listen mode (one connection, then exit)
 *   -p <port>   port to listen on (listen mode)
 *   -e <cmd>    execute <cmd> with the socket as its stdin/stdout/stderr
 *               (quote the whole command if it contains arguments)
 *   -w <secs>   connect timeout in seconds
 *   -v          verbose logging to stderr
 *
 * Build (MSVC, x64 and x86):
 *   vcvarsall.bat x64 && cl /nologo /O2 /W4 enci.c /Fe:enci64.exe ws2_32.lib
 *   vcvarsall.bat x86 && cl /nologo /O2 /W4 enci.c /Fe:enci32.exe ws2_32.lib
 */

#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#pragma comment(lib, "ws2_32.lib")

#define BUF_SIZE 16384

static int g_verbose = 0;

static void vlog(const char *fmt, ...)
{
    va_list ap;
    if (!g_verbose)
        return;
    va_start(ap, fmt);
    fprintf(stderr, "[enci] ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static void die(const char *what)
{
    fprintf(stderr, "enci: %s failed: %lu\n", what, GetLastError());
    exit(1);
}

/* ---- socket helpers --------------------------------------------------- */

static SOCKET tcp_socket(void)
{
    /* Inheritable handle: required so -e children can use it as stdio. */
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        die("socket");
    return s;
}

static SOCKET connect_to(const char *host, const char *port, int timeout_secs)
{
    struct addrinfo hints, *res, *ai;
    SOCKET s = INVALID_SOCKET;
    int rc;

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    rc = getaddrinfo(host, port, &hints, &res);
    if (rc != 0) {
        fprintf(stderr, "enci: getaddrinfo(%s): %s\n", host, gai_strerror(rc));
        exit(1);
    }

    for (ai = res; ai; ai = ai->ai_next) {
        int addrlen = (int)ai->ai_addrlen;
        s = tcp_socket();

        if (timeout_secs > 0) {
            /* Non-blocking connect with select() timeout. A failed connect
             * signals exceptfds (not writefds) on Windows, so watch both. */
            u_long nb = 1;
            fd_set wfds, efds;
            struct timeval tv;
            int soerr = 0, soerrlen = sizeof soerr;

            ioctlsocket(s, FIONBIO, &nb);
            rc = connect(s, ai->ai_addr, addrlen);
            if (rc == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
                FD_ZERO(&wfds);
                FD_ZERO(&efds);
                FD_SET(s, &wfds);
                FD_SET(s, &efds);
                tv.tv_sec = timeout_secs;
                tv.tv_usec = 0;
                rc = select(0, NULL, &wfds, &efds, &tv);
                if (rc > 0) {
                    getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&soerr, &soerrlen);
                    rc = soerr ? SOCKET_ERROR : 0;
                } else {
                    rc = SOCKET_ERROR; /* timeout */
                }
            }
            nb = 0;
            ioctlsocket(s, FIONBIO, &nb);
        } else {
            rc = connect(s, ai->ai_addr, addrlen);
        }

        if (rc == 0)
            break;
        closesocket(s);
        s = INVALID_SOCKET;
    }
    freeaddrinfo(res);

    if (s == INVALID_SOCKET) {
        fprintf(stderr, "enci: cannot connect to %s:%s\n", host, port);
        exit(1);
    }
    vlog("connected to %s:%s", host, port);
    return s;
}

static SOCKET listen_on(const char *port)
{
    struct addrinfo hints, *res = NULL;
    SOCKET ls, cs;
    struct sockaddr_in peer;
    int peerlen = sizeof peer;

    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;

    if (getaddrinfo(NULL, port, &hints, &res) != 0) {
        fprintf(stderr, "enci: getaddrinfo(port %s) failed\n", port);
        exit(1);
    }

    ls = tcp_socket();
    if (bind(ls, res->ai_addr, (int)res->ai_addrlen) == SOCKET_ERROR)
        die("bind");
    if (listen(ls, 1) == SOCKET_ERROR)
        die("listen");
    freeaddrinfo(res);

    vlog("listening on port %s", port);
    cs = accept(ls, (struct sockaddr *)&peer, &peerlen);
    if (cs == INVALID_SOCKET)
        die("accept");
    closesocket(ls);

    {
        char peerip[INET_ADDRSTRLEN];
        InetNtopA(AF_INET, &peer.sin_addr, peerip, sizeof peerip);
        vlog("connection from %s:%u", peerip, ntohs(peer.sin_port));
    }
    return cs;
}

/* ---- stdio <-> socket relay ------------------------------------------- */

struct relay_ctx {
    SOCKET sock;
    HANDLE file; /* stdin or stdout */
};

static DWORD WINAPI sock_to_out(LPVOID param)
{
    struct relay_ctx *ctx = (struct relay_ctx *)param;
    char buf[BUF_SIZE];
    int n;
    long total = 0;
    DWORD written;

    while ((n = recv(ctx->sock, buf, sizeof buf, 0)) > 0) {
        if (!WriteFile(ctx->file, buf, (DWORD)n, &written, NULL))
            break;
        total += n;
    }
    vlog("sock_to_out: %ld bytes, recv end n=%d err=%d", total, n,
         n == SOCKET_ERROR ? WSAGetLastError() : 0);
    /* Peer half-closed (or error). Do NOT shut down our send side here:
     * the in_to_sock thread may still be sending. */
    return 0;
}

static DWORD WINAPI in_to_sock(LPVOID param)
{
    struct relay_ctx *ctx = (struct relay_ctx *)param;
    char buf[BUF_SIZE];
    DWORD nread;
    long total = 0;
    const char *p;
    int left;

    while (ReadFile(ctx->file, buf, sizeof buf, &nread, NULL) && nread > 0) {
        p = buf;
        left = (int)nread;
        while (left > 0) {
            int sent = send(ctx->sock, p, left, 0);
            if (sent == SOCKET_ERROR) {
                vlog("in_to_sock: send failed err=%d", WSAGetLastError());
                return 0;
            }
            p += sent;
            left -= sent;
            total += sent;
        }
    }
    vlog("in_to_sock: %ld bytes sent", total);
    /* Local EOF: tell the peer we're done sending, keep receiving. */
    shutdown(ctx->sock, SD_SEND);
    return 0;
}

static void relay(SOCKET sock)
{
    struct relay_ctx to_out = { sock, GetStdHandle(STD_OUTPUT_HANDLE) };
    struct relay_ctx to_sock = { sock, GetStdHandle(STD_INPUT_HANDLE) };
    HANDLE threads[2];

    threads[0] = CreateThread(NULL, 0, sock_to_out, &to_out, 0, NULL);
    threads[1] = CreateThread(NULL, 0, in_to_sock, &to_sock, 0, NULL);
    if (!threads[0] || !threads[1])
        die("CreateThread");

    /* Remote direction ended (peer closed or error). Give the local
     * stdin->socket direction a grace window to flush pending input —
     * a peer FIN is only a half-close, our sends may still be wanted. */
    WaitForSingleObject(threads[0], INFINITE);
    WaitForSingleObject(threads[1], 3000);
    closesocket(sock);
    ExitProcess(0);
}

/* ---- -e program execution ----------------------------------------------
 *
 * Modern Windows rejects ReadFile/WriteFile on inherited socket handles
 * (ERROR_INVALID_PARAMETER), so the child gets anonymous pipes as stdio and
 * two threads relay between the pipes and the socket.
 */

struct exec_relay {
    SOCKET sock;
    HANDLE pipe;      /* pipe end owned by the parent */
    HANDLE stop_evt;  /* signaled when the other direction finishes */
};

/* socket -> child stdin */
static DWORD WINAPI exec_sock_to_pipe(LPVOID param)
{
    struct exec_relay *ctx = (struct exec_relay *)param;
    char buf[BUF_SIZE];
    int n;
    DWORD written;

    while ((n = recv(ctx->sock, buf, sizeof buf, 0)) > 0) {
        if (!WriteFile(ctx->pipe, buf, (DWORD)n, &written, NULL))
            break;
    }
    /* recv()==0 is only a half-close: the remote stopped sending but may
     * still read our child's output. Give the child EOF on stdin and let
     * the child->socket relay keep running; teardown happens when the
     * child exits or the socket errors. */
    CloseHandle(ctx->pipe);
    return 0;
}

/* child stdout/stderr -> socket */
static DWORD WINAPI exec_pipe_to_sock(LPVOID param)
{
    struct exec_relay *ctx = (struct exec_relay *)param;
    char buf[BUF_SIZE];
    DWORD nread;
    const char *p;
    int left;

    while (ReadFile(ctx->pipe, buf, sizeof buf, &nread, NULL) && nread > 0) {
        p = buf;
        left = (int)nread;
        while (left > 0) {
            int sent = send(ctx->sock, p, left, 0);
            if (sent == SOCKET_ERROR)
                goto done;
            p += sent;
            left -= sent;
        }
    }
done:
    /* Child closed its stdout (exited): half-close the socket. */
    shutdown(ctx->sock, SD_SEND);
    SetEvent(ctx->stop_evt);
    return 0;
}

static int run_with_socket(SOCKET sock, const char *cmdline)
{
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE in_read = NULL, in_write = NULL, out_read = NULL, out_write = NULL;
    HANDLE stop_evt = NULL, threads[2];
    struct exec_relay to_child, to_sock;
    char *cmdcopy = _strdup(cmdline);
    DWORD code = 0;

    if (!cmdcopy)
        die("strdup");

    memset(&sa, 0, sizeof sa);
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE; /* child ends must be inheritable */

    if (!CreatePipe(&in_read, &in_write, &sa, 0) ||
        !CreatePipe(&out_read, &out_write, &sa, 0))
        die("CreatePipe");

    /* Parent ends must NOT be inheritable, or the child holds them open
     * and the EOF logic never fires. */
    SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);

    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_read;
    si.hStdOutput = out_write;
    si.hStdError = out_write;

    if (!CreateProcessA(NULL, cmdcopy, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "enci: cannot start '%s': %lu\n", cmdline, GetLastError());
        return 1;
    }
    free(cmdcopy);

    /* Parent must drop its copies of the child's pipe ends. */
    CloseHandle(in_read);
    CloseHandle(out_write);

    stop_evt = CreateEvent(NULL, TRUE, FALSE, NULL);
    to_child.sock = sock; to_child.pipe = in_write;  to_child.stop_evt = stop_evt;
    to_sock.sock  = sock; to_sock.pipe  = out_read;  to_sock.stop_evt = stop_evt;

    threads[0] = CreateThread(NULL, 0, exec_sock_to_pipe, &to_child, 0, NULL);
    threads[1] = CreateThread(NULL, 0, exec_pipe_to_sock, &to_sock, 0, NULL);
    if (!stop_evt || !threads[0] || !threads[1])
        die("relay setup");

    /* Done when the child exits or either relay direction ends. */
    {
        HANDLE wait_on[2];
        DWORD why;
        wait_on[0] = pi.hProcess;
        wait_on[1] = stop_evt;
        why = WaitForMultipleObjects(2, wait_on, FALSE, INFINITE);
        if (why == WAIT_OBJECT_0) {
            /* Child exited: let the stdout relay drain buffered output
             * (the pipe EOFs once the child's handles are gone). */
            WaitForSingleObject(threads[1], 5000);
        }
    }

    GetExitCodeProcess(pi.hProcess, &code);
    vlog("child exited with code %lu", code);

    /* Tear down: unblock any thread stuck in recv()/ReadFile() and exit. */
    closesocket(sock);
    ExitProcess(code);
}

/* ---- main --------------------------------------------------------------- */

static void usage(void)
{
    fprintf(stderr,
        "usage: enci [-l] [-v] [-w secs] [-e cmd] <host> <port>\n"
        "       enci -l -p <port> [-v] [-e cmd]\n");
    exit(2);
}

int main(int argc, char **argv)
{
    int listen_mode = 0, timeout_secs = 0, i;
    const char *port = NULL, *host = NULL, *exec_cmd = NULL;
    WSADATA wsa;
    SOCKET sock;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-l")) {
            listen_mode = 1;
        } else if (!strcmp(argv[i], "-v")) {
            g_verbose = 1;
        } else if (!strcmp(argv[i], "-p") && i + 1 < argc) {
            port = argv[++i];
        } else if (!strcmp(argv[i], "-w") && i + 1 < argc) {
            timeout_secs = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "-e") && i + 1 < argc) {
            exec_cmd = argv[++i];
        } else if (argv[i][0] == '-') {
            usage();
        } else if (!host && !listen_mode) {
            host = argv[i];
        } else if (!port) {
            port = argv[i];
        } else {
            usage();
        }
    }

    if (listen_mode) {
        if (!port || host)
            usage();
    } else {
        if (!host || !port)
            usage();
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        die("WSAStartup");

    sock = listen_mode ? listen_on(port) : connect_to(host, port, timeout_secs);

    if (exec_cmd)
        return run_with_socket(sock, exec_cmd);

    relay(sock); /* never returns: exits the process when the peer closes */
}
