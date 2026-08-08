/*
 * sender.h — Public API for the arqft sender.
 *
 * Three-phase transfer:
 *   1. send_context()   — exchange session context numbers
 *   2. send_fileinfo()  — announce file name and size
 *   3. send_file()      — chunked data transfer with selective retransmission
 */
#pragma once
#include "../common/packet.h"

bool send_context (conn_t *c);
bool send_fileinfo(conn_t *c, fileinfo_t fi);
bool send_file    (conn_t *c, fileinfo_t fi, const char *file_path);
