/*
 * main_recv.c — arqft receiver entry point.
 *
 * Usage: ./receiver <sender-ip> <output-file> [local-port] [sender-port]
 *   local-port   default 1235 — port this receiver binds to
 *   sender-port  default 1234 — sender's known bound port (initial peer addr)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <time.h>
#include "receiver/receiver.h"

#define DEFAULT_LOCAL_PORT 1235
#define DEFAULT_SEND_PORT  1234

static void usage(const char *prog)
{
    fprintf(stderr,
        "Usage: %s <sender-ip> <output-file> [local-port] [sender-port]\n",
        prog);
}

int main(int argc, char *argv[])
{
    if (argc < 3) { usage(argv[0]); return EXIT_FAILURE; }

    const char *peer_ip  = argv[1];
    const char *out_path = argv[2];
    int local_port = (argc > 3) ? atoi(argv[3]) : DEFAULT_LOCAL_PORT;
    int peer_port  = (argc > 4) ? atoi(argv[4]) : DEFAULT_SEND_PORT;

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

    memset(&c.peer, 0, sizeof(c.peer));
    c.peer.sin_family = AF_INET;
    c.peer.sin_port   = htons((uint16_t)peer_port);
    if (inet_pton(AF_INET, peer_ip, &c.peer.sin_addr) != 1) {
        fprintf(stderr, "invalid IP: %s\n", peer_ip); return EXIT_FAILURE;
    }

    printf("[arqft:receiver] listening on :%d  sender %s:%d\n",
           local_port, peer_ip, peer_port);

    if (!receiver_run(&c, out_path)) {
        fprintf(stderr, "[arqft:receiver] transfer failed\n");
        close(c.sfd);
        return EXIT_FAILURE;
    }

    close(c.sfd);
    return EXIT_SUCCESS;
}
