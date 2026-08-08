/*
 * sender.c — arqft sender implementation.
 *
 * Uses a single bound socket so the receiver always has a known return
 * address for ACKs.  All control and data traffic flows through one fd.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include "sender.h"

/* -----------------------------------------------------------------------
 * Internal helpers
 * ----------------------------------------------------------------------- */

static int compute_total_packets(int file_size)
{
    return file_size / P_SIZE + (file_size % P_SIZE > 0 ? 1 : 0);
}

/*
 * read_chunk — read one P_SIZE chunk at 0-indexed pack_no.
 * Offset = pack_no * P_SIZE; last chunk may be smaller than P_SIZE.
 * Returns bytes read, or -1 on seek error.
 */
static int read_chunk(FILE *fp, int pack_no, data_pkt_t *out)
{
    long offset = (long)pack_no * P_SIZE;
    if (fseek(fp, offset, SEEK_SET) != 0) { perror("fseek"); return -1; }
    size_t n = fread(out->data, 1, P_SIZE, fp);
    out->size = (int)n;
    return (int)n;
}

static bool send_pkt(conn_t *c, const packet_t *p)
{
    ssize_t s = sendto(c->sfd, p, sizeof(packet_t), 0,
                       (struct sockaddr *)&c->peer, sizeof(c->peer));
    return s > 0;
}

/*
 * recv_pkt — receive one packet and update c->peer to the actual source
 * address. Returns true if the packet type matches the expected type.
 */
static bool recv_pkt(conn_t *c, int want_type, packet_t *out)
{
    socklen_t len = sizeof(c->peer);
    ssize_t n = recvfrom(c->sfd, out, sizeof(packet_t), 0,
                         (struct sockaddr *)&c->peer, &len);
    return (n > 0 && out->packet_type == want_type);
}

/*
 * exchange — send req, wait for a reply of want_type.
 * Retries with capped exponential backoff up to MAX_RETRIES times.
 */
static bool exchange(conn_t *c, const packet_t *req, int want_type, packet_t *rep)
{
    int delay_ms = RETRY_DELAY_MS;
    for (int i = 0; i < MAX_RETRIES; i++) {
        if (!send_pkt(c, req)) return false;
        if (recv_pkt(c, want_type, rep)) return true;
        if (delay_ms < MAX_BACKOFF_MS) delay_ms *= 2;
        struct timespec ts;
        ts.tv_sec  = delay_ms / 1000;
        ts.tv_nsec = (delay_ms % 1000) * 1000000L;
        nanosleep(&ts, NULL);
    }
    return false;
}

/* -----------------------------------------------------------------------
 * Public API
 * ----------------------------------------------------------------------- */

bool send_context(conn_t *c)
{
    packet_t req = { .context_no = -1, .packet_type = PKT_CONTEXT, .pack_no = 0 };
    req.data.ct.context_no = c->my_ctx;
    packet_t rep;
    if (!exchange(c, &req, PKT_CONTEXT, &rep)) {
        fprintf(stderr, "[arqft:sender] context negotiation failed\n");
        return false;
    }
    c->peer_ctx = rep.data.ct.context_no;
    printf("[arqft:sender] context ok  mine=%d  peer=%d\n", c->my_ctx, c->peer_ctx);
    return true;
}

bool send_fileinfo(conn_t *c, fileinfo_t fi)
{
    packet_t req = { .context_no = c->peer_ctx, .packet_type = PKT_FILEINFO, .pack_no = 0 };
    req.data.fi = fi;
    packet_t rep;
    if (!exchange(c, &req, PKT_FILEINFO, &rep)) {
        fprintf(stderr, "[arqft:sender] file info not acknowledged\n");
        return false;
    }
    printf("[arqft:sender] file info acknowledged\n");
    return true;
}

/*
 * send_file — selective-repeat ARQ data transfer.
 *
 * Maintains confirmed[0..total-1]; iterates windows of unconfirmed packets,
 * sends them, then requests an ACK.  The receiver responds with the subset
 * of the window it still needs.  Window grows on clean rounds (doubling up
 * to MAX_WINDOW) and shrinks to the missing count when loss exceeds 25%.
 */
bool send_file(conn_t *c, fileinfo_t fi, const char *file_path)
{
    int total = compute_total_packets(fi.file_size);
    if (total <= 0) return false;

    int *confirmed = calloc(total, sizeof(int));
    if (!confirmed) { perror("calloc"); return false; }

    FILE *fp = fopen(file_path, "rb");
    if (!fp) { perror("fopen"); free(confirmed); return false; }

    int window_size = (INIT_WINDOW < total) ? INIT_WINDOW : total;
    int remaining   = total;
    bool ret        = false;

    while (remaining > 0) {
        int window[MAX_WINDOW];
        int wlen = 0;
        for (int i = 0; i < total && wlen < window_size; i++)
            if (!confirmed[i]) window[wlen++] = i;
        if (wlen == 0) break;

        packet_t dpkt = { .context_no = c->peer_ctx, .packet_type = PKT_DATA };
        for (int w = 0; w < wlen; w++) {
            if (read_chunk(fp, window[w], &dpkt.data.dp) < 0) goto done;
            dpkt.pack_no = window[w];
            send_pkt(c, &dpkt);
        }

        packet_t ack_req = { .context_no = c->peer_ctx, .packet_type = PKT_ACK, .pack_no = 0 };
        ack_req.data.akw.akw_type = ACK_MISSING;
        ack_req.data.akw.pac_size = wlen;
        for (int w = 0; w < wlen; w++) ack_req.data.akw.pac[w] = window[w];

        packet_t ack_rep;
        if (!exchange(c, &ack_req, PKT_ACK, &ack_rep)) {
            fprintf(stderr, "[arqft:sender] ACK exchange timed out\n");
            goto done;
        }

        int n_missing = ack_rep.data.akw.pac_size;

        for (int w = 0; w < wlen; w++) {
            bool still_missing = false;
            for (int m = 0; m < n_missing; m++)
                if (ack_rep.data.akw.pac[m] == window[w]) { still_missing = true; break; }
            if (!still_missing && !confirmed[window[w]]) {
                confirmed[window[w]] = 1;
                remaining--;
            }
        }

        if (n_missing == 0)
            window_size = (window_size * 2 < MAX_WINDOW) ? window_size * 2 : MAX_WINDOW;
        else if (n_missing > wlen / 4)
            window_size = n_missing;

        printf("[arqft:sender] %d / %d packets confirmed\n", total - remaining, total);
    }

    /*
     * Close handshake — loop until receiver confirms it has everything.
     * If the receiver replies ACK_MISSING (packets lost on final window),
     * retransmit exactly those packets and retry the close.
     */
    {
        packet_t close_req = { .context_no = c->peer_ctx, .packet_type = PKT_ACK };
        close_req.data.akw.akw_type = ACK_CLOSE;

        for (int attempt = 0; attempt < MAX_RETRIES; attempt++) {
            packet_t close_rep;
            if (!exchange(c, &close_req, PKT_ACK, &close_rep)) {
                fprintf(stderr, "[arqft:sender] close handshake timed out\n");
                goto done;
            }

            if (close_rep.data.akw.akw_type == ACK_CLOSE) {
                printf("[arqft:sender] transfer complete — %d packets\n", total);
                ret = true;
                goto done;
            }

            /* Receiver still has missing packets — retransmit them */
            int n_left = close_rep.data.akw.pac_size;
            printf("[arqft:sender] close: retransmitting %d missing packet(s)\n", n_left);
            packet_t dpkt = { .context_no = c->peer_ctx, .packet_type = PKT_DATA };
            for (int m = 0; m < n_left; m++) {
                int idx = close_rep.data.akw.pac[m];
                if (idx < 0 || idx >= total) continue;
                if (read_chunk(fp, idx, &dpkt.data.dp) < 0) goto done;
                dpkt.pack_no = idx;
                send_pkt(c, &dpkt);
            }
        }
        fprintf(stderr, "[arqft:sender] close failed after max retries\n");
    }

done:
    fclose(fp);
    free(confirmed);
    return ret;
}
