/*
 * receiver.h — Public API for the arqft receiver.
 */
#pragma once
#include "../common/packet.h"

/*
 * receiver_run — receive one complete file transfer into out_path.
 * Blocks until the transfer finishes or a fatal error occurs.
 * Returns true on a verified complete transfer, false otherwise.
 */
bool receiver_run(conn_t *c, const char *out_path);
