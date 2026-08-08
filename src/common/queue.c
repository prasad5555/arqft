/*
 * queue.c — Thread-safe FIFO queue for packet_t values.
 *
 * Stores each packet by value (heap copy), so callers may safely
 * reuse their stack buffer after enqueue returns.
 * queue_mark_done() allows graceful shutdown: wakes the consumer,
 * which drains remaining items before exiting.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "queue.h"

/* ---- internal ---------------------------------------------------------- */

static queue_node_t *node_create(const packet_t *pkt)
{
    queue_node_t *n = malloc(sizeof(queue_node_t));
    if (!n) { perror("queue: malloc"); return NULL; }
    memcpy(&n->val, pkt, sizeof(packet_t));
    n->next = NULL;
    return n;
}

/* ---- public API -------------------------------------------------------- */

queue_t *queue_create(void)
{
    queue_t *q = malloc(sizeof(queue_t));
    if (!q) { perror("queue_create: malloc"); return NULL; }
    q->front = q->rear = NULL;
    q->size  = 0;
    pthread_mutex_init(&q->lock,      NULL);
    pthread_cond_init (&q->not_full,  NULL);
    pthread_cond_init (&q->not_empty, NULL);
    return q;
}

void queue_destroy(queue_t *q)
{
    if (!q) return;
    pthread_mutex_lock(&q->lock);
    queue_node_t *cur = q->front;
    while (cur) {
        queue_node_t *tmp = cur->next;
        free(cur);
        cur = tmp;
    }
    pthread_mutex_unlock(&q->lock);
    pthread_mutex_destroy(&q->lock);
    pthread_cond_destroy(&q->not_full);
    pthread_cond_destroy(&q->not_empty);
    free(q);
}

/*
 * queue_enqueue — add a packet; blocks if the queue is at capacity.
 */
void queue_enqueue(queue_t *q, const packet_t *pkt)
{
    pthread_mutex_lock(&q->lock);
    while (q->size >= QUEUE_MAXSIZE)
        pthread_cond_wait(&q->not_full, &q->lock);

    queue_node_t *n = node_create(pkt);
    if (!n) { pthread_mutex_unlock(&q->lock); return; }

    if (!q->rear) {
        q->front = q->rear = n;
    } else {
        q->rear->next = n;
        q->rear       = n;
    }
    q->size++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
}

/*
 * queue_dequeue — remove the front item into *out.
 * Returns 1 if an item was returned, 0 if the queue is empty and done.
 * Blocks when empty but not yet signalled done.
 */
int queue_dequeue(queue_t *q, packet_t *out)
{
    pthread_mutex_lock(&q->lock);
    while (q->size == 0)
        pthread_cond_wait(&q->not_empty, &q->lock);

    if (q->size == 0) {
        pthread_mutex_unlock(&q->lock);
        return 0;
    }

    queue_node_t *tmp = q->front;
    memcpy(out, &tmp->val, sizeof(packet_t));
    q->front = q->front->next;
    if (!q->front) q->rear = NULL;
    q->size--;
    free(tmp);
    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->lock);
    return 1;
}

/* Wake all blocked consumers so they can re-evaluate the done condition. */
void queue_mark_done(queue_t *q)
{
    pthread_mutex_lock(&q->lock);
    pthread_cond_broadcast(&q->not_empty);
    pthread_mutex_unlock(&q->lock);
}

int queue_is_full(queue_t *q)
{
    pthread_mutex_lock(&q->lock);
    int r = (q->size >= QUEUE_MAXSIZE);
    pthread_mutex_unlock(&q->lock);
    return r;
}

int queue_is_empty(queue_t *q)
{
    pthread_mutex_lock(&q->lock);
    int r = (q->size == 0);
    pthread_mutex_unlock(&q->lock);
    return r;
}
