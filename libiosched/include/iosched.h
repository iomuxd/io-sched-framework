#ifndef IOSCHED_H
#define IOSCHED_H

#include <stdint.h>

typedef struct iosched_handle iosched_handle_t;

/* Connect to ioschedd, register app_name. Returns NULL on failure. */
iosched_handle_t *io_connect(const char *app_name);

/* Send DISCONNECT, close socket, free handle. Safe to pass NULL. */
void io_disconnect(iosched_handle_t *h);

/* Submit an async I/O request. Allocates a fresh REQ_ID into *out_req_id.
 * Returns 0 on send success, -1 on transport error. */
int io_submit(iosched_handle_t *h,
              uint8_t cmd, uint8_t dev,
              uint8_t pri, uint32_t deadline_ms,
              const void *payload, uint16_t payl_len,
              uint32_t *out_req_id);

/* Block until response for req_id arrives. Out-of-order responses fail (no buffering yet).
 * Writes IPC STATUS to *out_status; copies up to *inout_payl_len bytes into out_payload
 * and updates *inout_payl_len with actual length received.
 * Returns 0 on success, -1 on transport/protocol error. */
int io_wait(iosched_handle_t *h, uint32_t req_id,
            uint8_t *out_status,
            void *out_payload, uint16_t *inout_payl_len);

/* Block until the NEXT response arrives, whatever its req_id (open-loop drain).
 * Unlike io_wait this does not match a specific req_id — it reports whichever
 * response the daemon sent next via *out_req_id, so a caller with many requests
 * outstanding can match it against its own submit-time table. Call only when the
 * socket is readable (e.g. after poll()) to avoid blocking. Same payload-copy
 * semantics as io_wait. Returns 0 on success, -1 on transport/protocol error. */
int io_recv(iosched_handle_t *h, uint32_t *out_req_id,
            uint8_t *out_status,
            void *out_payload, uint16_t *inout_payl_len);

/* Underlying Unix-socket fd, for poll()/select() in open-loop clients that
 * interleave io_submit with io_recv. Returns -1 if h is NULL. Do not close it. */
int io_fd(iosched_handle_t *h);

/* Sync wrappers: submit + wait. Returns IPC STATUS code (0 = OK), -1 on transport error. */
int io_read(iosched_handle_t *h, uint8_t dev, uint16_t *out_value);
int io_write(iosched_handle_t *h, uint8_t dev, uint16_t value);

typedef struct {
    uint8_t  policy;
    uint8_t  q_len;
    uint32_t total_reqs;
    uint8_t  client_cnt;
    uint16_t avg_wait_ms;
} iosched_status_t;

int io_get_status(iosched_handle_t *h, iosched_status_t *out);

#endif /* IOSCHED_H */
