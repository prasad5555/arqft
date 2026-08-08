/*
 * queue.h — Thread-safe bounded FIFO queue for packet_t values.
 *
 * One thread may enqueue while another dequeues without data races.
 * The queue stores packet_t by value so callers may reuse their buffer
 * after enqueue returns.
 */
#pragma once

#include <pthread.h>
#include "packet.h"

#define QUEUE_MAXSIZE 512

typedef struct queue_node {
    packet_t          val;
    struct queue_node *next;
} queue_node_t;

typedef struct {
    queue_node_t   *front;
    queue_node_t   *rear;
    int             size;
    pthread_mutex_t lock;
    pthread_cond_t  not_full;
    pthread_cond_t  not_empty;
} queue_t;

queue_t *queue_create(void);
void     queue_destroy(queue_t *q);

void queue_enqueue  (queue_t *q, const packet_t *pkt);
int  queue_dequeue  (queue_t *q, packet_t *out);   /* 1=item returned, 0=done+empty */
void queue_mark_done(queue_t *q);
int  queue_is_full  (queue_t *q);
int  queue_is_empty (queue_t *q);
