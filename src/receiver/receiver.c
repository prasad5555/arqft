/*
 * receiver.c — arqft receiver implementation.
 *
 * Producer/consumer architecture:
 *   producer (main thread)  — calls recvfrom() in a loop, enqueues packets.
 *   consumer (worker thread) — drains the queue, handles protocol state,
 *                              writes file data, and sends ACKs.
 *
 * On the first received packet the sender's actual source address is
 * captured into conn_t.peer so all subsequent ACKs reach the right port.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <pthread.h>
#include "../common/queue.h"
#include "receiver.h"

/* -----------------------------------------------------------------------
 * Consumer state — owned and accessed exclusively by the consumer thread
 * except for the 'done' flag which the producer reads under no lock
 * (volatile int is sufficient for a simple termination flag).
 * ----------------------------------------------------------------------- */
typedef struct {
    queue_t     *q;
    conn_t      *c;
    const char  *out_path;
    volatile int done;
    int          total_packets;
    int         *pac_array;     /* pac_array[i] == 1 once packet i is written */
    FILE        *fp;
} cstate_t;

/* -----------------------------------------------------------------------
 * Internal helpers
 * ----------------------------------------------------------------------- */

static bool send_pkt(conn_t *c, const packet_t *p)
{
    ssize_t n = sendto(c->sfd, p, sizeof(packet_t), 0,
                       (struct sockaddr *)&c->peer, sizeof(c->peer));
    return n > 0;
}

static void handle_context(cstate_t *st, const packet_t *in)
{
    st->c->peer_ctx = in->data.ct.context_no;
    packet_t rep = { .context_no = st->c->peer_ctx,
                     .packet_type = PKT_CONTEXT, .pack_no = 0 };
    rep.data.ct.context_no = st->c->my_ctx;
    send_pkt(st->c, &rep);
    printf("[arqft:receiver] context ok  mine=%d  peer=%d\n",
           st->c->my_ctx, st->c->peer_ctx);
}

static bool handle_fileinfo(cstate_t *st, const packet_t *in)
{
    int fs = in->data.fi.file_size;
    st->total_packets = fs / P_SIZE + (fs % P_SIZE > 0 ? 1 : 0);

    st->pac_array = calloc(st->total_packets, sizeof(int));
    if (!st->pac_array) { perror("calloc"); return false; }

    st->fp = fopen(st->out_path, "wb");
    if (!st->fp) { perror("fopen"); free(st->pac_array); return false; }

    packet_t rep = { .context_no = st->c->peer_ctx,
                     .packet_type = PKT_FILEINFO, .pack_no = 0 };
    rep.data.fi = in->data.fi;
    send_pkt(st->c, &rep);
    printf("[arqft:receiver] file '%s'  %d bytes  %d packets\n",
           in->data.fi.file_name, fs, st->total_packets);
    return true;
}

/*
 * handle_data — seek to the packet's position and write exactly dp->size
 * bytes.  Duplicate packets (already in pac_array) are silently dropped.
 */
static void handle_data(cstate_t *st, const packet_t *in)
{
    int pno = in->pack_no;
    if (pno < 0 || pno >= st->total_packets || st->pac_array[pno]) return;

    long offset = (long)pno * P_SIZE;
    if (fseek(st->fp, offset, SEEK_SET) != 0) { perror("fseek"); return; }

    const data_pkt_t *dp = &in->data.dp;
    if (fwrite(dp->data, 1, (size_t)dp->size, st->fp) == (size_t)dp->size)
        st->pac_array[pno] = 1;
    else
        perror("fwrite");
}

/*
 * handle_ack — respond to an ACK packet from the sender.
 *
 * ACK_MISSING: sender reports which indices it just sent; we reply with
 *   the subset we still need so the sender can retransmit only those.
 *
 * ACK_CLOSE: sender believes transfer is complete; we do a final scan and
 *   either confirm close or report remaining missing indices.
 */
static void handle_ack(cstate_t *st, const packet_t *in)
{
    const ack_t *req = &in->data.akw;
    packet_t rep = { .context_no = st->c->peer_ctx,
                     .packet_type = PKT_ACK, .pack_no = 0 };

    switch (req->akw_type) {

    case ACK_MISSING: {
        ack_t res = { .akw_type = ACK_MISSING, .pac_size = 0 };
        for (int i = 0; i < req->pac_size; i++) {
            int idx = req->pac[i];
            if (idx >= 0 && idx < st->total_packets && !st->pac_array[idx])
                res.pac[res.pac_size++] = idx;
        }
        rep.data.akw = res;
        send_pkt(st->c, &rep);
        break;
    }

    case ACK_CLOSE: {
        ack_t res = { .akw_type = ACK_MISSING, .pac_size = 0 };
        for (int i = 0; i < st->total_packets && res.pac_size < MAX_PAC_IN_ACK; i++)
            if (!st->pac_array[i]) res.pac[res.pac_size++] = i;

        if (res.pac_size == 0) {
            rep.data.akw = (ack_t){ .akw_type = ACK_CLOSE, .pac_size = 0 };
            send_pkt(st->c, &rep);
            st->done = 0;
            printf("[arqft:receiver] all %d packets received\n", st->total_packets);
        } else {
            res.akw_type = ACK_MISSING;
            rep.data.akw = res;
            send_pkt(st->c, &rep);
            printf("[arqft:receiver] close deferred: %d packets still missing\n",
                   res.pac_size);
        }
        break;
    }

    default:
        break;
    }
}

/* -----------------------------------------------------------------------
 * Consumer thread
 * ----------------------------------------------------------------------- */

static void *consumer_thread(void *arg)
{
    cstate_t *st = (cstate_t *)arg;
    packet_t pkt;
    bool fileinfo_received = false;

    while (st->done) {
        if (!queue_dequeue(st->q, &pkt)) break;

        switch (pkt.packet_type) {
        case PKT_CONTEXT:
            handle_context(st, &pkt);
            break;
        case PKT_FILEINFO:
            if (!fileinfo_received) {
                if (!handle_fileinfo(st, &pkt)) { st->done = 0; break; }
                fileinfo_received = true;
            } else {
                /* Retransmitted fileinfo — re-send ACK */
                packet_t rep = { .context_no = st->c->peer_ctx,
                                 .packet_type = PKT_FILEINFO };
                rep.data.fi = pkt.data.fi;
                send_pkt(st->c, &rep);
            }
            break;
        case PKT_DATA:
            if (fileinfo_received) handle_data(st, &pkt);
            break;
        case PKT_ACK:
            if (fileinfo_received) handle_ack(st, &pkt);
            break;
        default:
            break;
        }
    }

    if (st->fp) { fclose(st->fp); st->fp = NULL; }
    pthread_exit(NULL);
}

/* -----------------------------------------------------------------------
 * Public API
 * ----------------------------------------------------------------------- */

bool receiver_run(conn_t *c, const char *out_path)
{
    struct timeval tv;
    tv.tv_sec  = 0;
    tv.tv_usec = RECV_WAIT_US;
    setsockopt(c->sfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    queue_t *q = queue_create();
    if (!q) return false;

    cstate_t st = { .q = q, .c = c, .out_path = out_path,
                    .done = 1, .total_packets = 0,
                    .pac_array = NULL, .fp = NULL };

    pthread_t tid;
    if (pthread_create(&tid, NULL, consumer_thread, &st) != 0) {
        perror("pthread_create");
        queue_destroy(q);
        return false;
    }

    printf("[arqft:receiver] ready — writing to '%s'\n", out_path);

    packet_t pkt;
    int idle        = 0;
    bool peer_known = false;

    while (st.done && idle < MAX_RETRIES) {
        struct sockaddr_in src;
        socklen_t src_len = sizeof(src);
        ssize_t n = recvfrom(c->sfd, &pkt, sizeof(packet_t), 0,
                             (struct sockaddr *)&src, &src_len);
        if (n > 0) {
            if (!peer_known) {
                c->peer    = src;
                peer_known = true;
            }
            queue_enqueue(q, &pkt);
            idle = 0;
        } else {
            idle = queue_is_empty(q) ? idle + 1 : 0;
        }
    }

    if (st.done) st.done = 0;
    queue_mark_done(q);

    void *retval;
    pthread_join(tid, &retval);

    bool success = false;
    if (st.pac_array && st.total_packets > 0) {
        int missing = 0;
        for (int i = 0; i < st.total_packets; i++)
            if (!st.pac_array[i]) missing++;
        success = (missing == 0);
        if (!success)
            fprintf(stderr, "[arqft:receiver] incomplete: %d packets missing\n", missing);
    }

    if (st.pac_array) free(st.pac_array);
    queue_destroy(q);
    return success;
}
