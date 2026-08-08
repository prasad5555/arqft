/*
 * main_send.c — arqft sender entry point.
 *
 * Usage: ./sender <receiver-ip> <file> [receiver-port] [local-port]
 *   receiver-port  default 1235 — port the receiver is bound to
 *   local-port     default 1234 — port this sender binds to (must be
 *                                 fixed so the receiver can send ACKs back)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <sys/stat.h>
#include <time.h>
#include "sender/sender.h"

#define DEFAULT_RECV_PORT  1235
#define DEFAULT_LOCAL_PORT 1234

static void usage(const char *prog)
{
    fprintf(stderr,
        "Usage: %s <receiver-ip> <file> [receiver-port] [local-port]\n",
        prog);
}

int main(int argc, char *argv[])
{
    if (argc < 3) { usage(argv[0]); return EXIT_FAILURE; }

    const char *peer_ip   = argv[1];
    const char *file_path = argv[2];
    int peer_port  = (argc > 3) ? atoi(argv[3]) : DEFAULT_RECV_PORT;
    int local_port = (argc > 4) ? atoi(argv[4]) : DEFAULT_LOCAL_PORT;

    struct stat sb;
    if (stat(file_path, &sb) != 0 || !S_ISREG(sb.st_mode)) {
        perror("stat"); return EXIT_FAILURE;
    }

    conn_t c;
    memset(&c, 0, sizeof(c));
    c.my_ctx = (int)(((unsigned)time(NULL) ^ (unsigned)getpid()) % 10000);

    c.sfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (c.sfd < 0) { perror("socket"); return EXIT_FAILURE; }

    struct sockaddr_in local;
    memset(&local, 0, sizeof(local));
    local.sin_family      = AF_INET;
    local.sin_addr.s_addr = INADDR_ANY;
    local.sin_port        = htons((uint16_t)local_port);
    if (bind(c.sfd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        perror("bind"); return EXIT_FAILURE;
    }

    struct timeval tv;
    tv.tv_sec  = 0;
    tv.tv_usec = RECV_WAIT_US;
    setsockopt(c.sfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    memset(&c.peer, 0, sizeof(c.peer));
    c.peer.sin_family = AF_INET;
    c.peer.sin_port   = htons((uint16_t)peer_port);
    if (inet_pton(AF_INET, peer_ip, &c.peer.sin_addr) != 1) {
        fprintf(stderr, "invalid IP: %s\n", peer_ip); return EXIT_FAILURE;
    }

    fileinfo_t fi;
    memset(&fi, 0, sizeof(fi));
    fi.file_size = (int)sb.st_size;
    const char *base = strrchr(file_path, '/');
    strncpy(fi.file_name, base ? base + 1 : file_path, sizeof(fi.file_name) - 1);

    printf("[arqft:sender] '%s'  %d bytes  →  %s:%d\n",
           fi.file_name, fi.file_size, peer_ip, peer_port);

    if (!send_context(&c))             { fprintf(stderr, "context negotiation failed\n");  close(c.sfd); return EXIT_FAILURE; }
    if (!send_fileinfo(&c, fi))        { fprintf(stderr, "file info handshake failed\n");  close(c.sfd); return EXIT_FAILURE; }
    if (!send_file(&c, fi, file_path)) { fprintf(stderr, "data transfer failed\n");        close(c.sfd); return EXIT_FAILURE; }

    close(c.sfd);
    return EXIT_SUCCESS;
}
