/*
 * packet.h — Protocol types and constants for arqft.
 *
 * Single source of truth for all wire-format structs and protocol constants.
 * Both sender and receiver include only this header for shared definitions.
 */
#pragma once

#include <stdbool.h>
#include <netinet/in.h>
#include <sys/time.h>

/* -----------------------------------------------------------------------
 * Tuning constants
 * ----------------------------------------------------------------------- */
#define P_SIZE          480
#define MAX_PAC_IN_ACK  (P_SIZE / (int)sizeof(int))  /* 120 indices per ACK  */
#define RECV_WAIT_US    200000      /* recvfrom timeout: 200 ms               */
#define MAX_RETRIES     300
#define RETRY_DELAY_MS  50
#define MAX_BACKOFF_MS  2000
#define INIT_WINDOW     16
#define MAX_WINDOW      MAX_PAC_IN_ACK

/* -----------------------------------------------------------------------
 * Packet type field values
 * ----------------------------------------------------------------------- */
#define PKT_CONTEXT     1
#define PKT_FILEINFO    2
#define PKT_DATA        3
#define PKT_ACK         4

/* -----------------------------------------------------------------------
 * ACK sub-type field values
 * ----------------------------------------------------------------------- */
#define ACK_MISSING     1   /* pac[] holds indices still missing at receiver  */
#define ACK_ALLRECVD    2   /* all packets confirmed                          */
#define ACK_CLOSE       3   /* sender signals end of transfer                 */

/* -----------------------------------------------------------------------
 * Payload structs
 * ----------------------------------------------------------------------- */
typedef struct { int context_no; } ctx_t;

typedef struct {
    char file_name[100];
    int  file_size;
} fileinfo_t;

typedef struct {
    char data[P_SIZE];
    int  size;          /* bytes valid in data[]; last chunk may be < P_SIZE */
} data_pkt_t;

typedef struct {
    int akw_type;
    int pac[MAX_PAC_IN_ACK];
    int pac_size;
} ack_t;

typedef union {
    ack_t      akw;
    data_pkt_t dp;
    fileinfo_t fi;
    ctx_t      ct;
} stream_t;

/*
 * packet_t — the wire packet.
 * Fixed size; packet_type determines how to interpret the data union.
 */
typedef struct {
    int      context_no;
    int      packet_type;
    int      pack_no;       /* 0-indexed chunk sequence number */
    stream_t data;
} packet_t;

/*
 * conn_t — per-session connection state.
 *
 * One bound socket (sfd) handles both send and receive.
 * peer holds the remote address; updated on first recvfrom so the actual
 * source port of the remote end is always used for replies.
 */
typedef struct {
    int                sfd;
    struct sockaddr_in peer;
    int                my_ctx;
    int                peer_ctx;
} conn_t;
