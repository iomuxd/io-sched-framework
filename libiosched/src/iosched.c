#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>

#include "iosched.h"
#include "iosched/types.h"

struct iosched_handle {
    int      fd;
    uint8_t  cid;
    uint32_t next_req_id;
};

static int read_exact(int fd, void *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, (char *)buf + off, len - off);
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static int write_all(int fd, const void *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, (const char *)buf + off, len - off);
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

iosched_handle_t *io_connect(const char *app_name) {
    if (app_name == NULL) return NULL;

    iosched_handle_t *h = malloc(sizeof(*h));
    if (h == NULL) return NULL;

    h->fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (h->fd < 0) { free(h); return NULL; }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, IPC_SOCKET_PATH, sizeof(addr.sun_path) - 1);
    if (connect(h->fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(h->fd); free(h); return NULL;
    }

    size_t name_len = strlen(app_name);
    if (name_len > 31) name_len = 31;

    uint8_t buf[5 + 31];
    uint16_t total = (uint16_t)(5 + name_len);
    memcpy(buf + 0, &total, 2);
    buf[2] = IPC_CONNECT;
    buf[3] = 0;
    buf[4] = (uint8_t)name_len;
    memcpy(buf + 5, app_name, name_len);

    if (write_all(h->fd, buf, total) < 0) {
        close(h->fd); free(h); return NULL;
    }

    ipc_connect_ack_t ack;
    if (read_exact(h->fd, &ack, sizeof(ack)) < 0
            || ack.header.type != IPC_CONNECT_ACK
            || ack.status != IPC_STATUS_OK) {
        close(h->fd); free(h); return NULL;
    }

    h->cid         = ack.header.cid;
    h->next_req_id = 1;
    return h;
}

void io_disconnect(iosched_handle_t *h) {
    if (h == NULL) return;
    ipc_disconnect_t msg;
    msg.header.len  = sizeof(msg);
    msg.header.type = IPC_DISCONNECT;
    msg.header.cid  = h->cid;
    (void)write_all(h->fd, &msg, sizeof(msg));
    close(h->fd);
    free(h);
}

int io_submit(iosched_handle_t *h,
              uint8_t cmd, uint8_t dev,
              uint8_t pri, uint32_t deadline_ms,
              const void *payload, uint16_t payl_len,
              uint32_t *out_req_id) {
    if (h == NULL || out_req_id == NULL) return -1;

    uint16_t total = (uint16_t)(sizeof(ipc_io_request_t) + payl_len);
    uint8_t *buf = malloc(total);
    if (buf == NULL) return -1;

    ipc_io_request_t *req = (ipc_io_request_t *)buf;
    req->header.len  = total;
    req->header.type = IPC_IO_REQUEST;
    req->header.cid  = h->cid;
    req->req_id      = h->next_req_id;
    req->cmd         = cmd;
    req->dev         = dev;
    req->pri         = pri;
    req->deadline    = deadline_ms;
    req->payl_len    = payl_len;
    if (payl_len > 0 && payload != NULL)
        memcpy(req->payload, payload, payl_len);

    int rc = write_all(h->fd, buf, total);
    free(buf);
    if (rc < 0) return -1;

    *out_req_id = h->next_req_id++;
    return 0;
}

/* Read one IPC_IO_RESPONSE frame: its req_id, status, and up to *inout_payl_len
 * payload bytes (any overflow is drained so the stream stays framed). Shared by
 * io_wait (matches a req_id) and io_recv (reports whatever arrived). Unlike the
 * old inline io_wait, the payload is always drained even on a non-matching frame
 * — required once more than one request can be outstanding. Returns 0 / -1. */
static int recv_response(iosched_handle_t *h, uint32_t *out_req_id,
                         uint8_t *out_status,
                         void *out_payload, uint16_t *inout_payl_len) {
    ipc_header_t hdr;
    if (read_exact(h->fd, &hdr, sizeof(hdr)) < 0) return -1;
    if (hdr.type != IPC_IO_RESPONSE) return -1;

    uint32_t r_req_id;
    uint8_t  r_status;
    uint16_t r_payl_len;
    if (read_exact(h->fd, &r_req_id,   sizeof(r_req_id))   < 0) return -1;
    if (read_exact(h->fd, &r_status,   sizeof(r_status))   < 0) return -1;
    if (read_exact(h->fd, &r_payl_len, sizeof(r_payl_len)) < 0) return -1;

    if (r_payl_len > 0) {
        uint16_t copy = (inout_payl_len && *inout_payl_len < r_payl_len)
                        ? *inout_payl_len : r_payl_len;
        if (copy > 0 && out_payload != NULL) {
            if (read_exact(h->fd, out_payload, copy) < 0) return -1;
        }
        if (r_payl_len > copy) {
            uint8_t junk[64];
            uint16_t left = (uint16_t)(r_payl_len - copy);
            while (left > 0) {
                size_t chunk = left < sizeof(junk) ? left : sizeof(junk);
                if (read_exact(h->fd, junk, chunk) < 0) return -1;
                left -= (uint16_t)chunk;
            }
        }
        if (inout_payl_len) *inout_payl_len = r_payl_len;
    } else if (inout_payl_len) {
        *inout_payl_len = 0;
    }

    if (out_req_id) *out_req_id = r_req_id;
    *out_status = r_status;
    return 0;
}

int io_wait(iosched_handle_t *h, uint32_t req_id,
            uint8_t *out_status,
            void *out_payload, uint16_t *inout_payl_len) {
    if (h == NULL || out_status == NULL) return -1;

    uint32_t r_req_id;
    if (recv_response(h, &r_req_id, out_status, out_payload, inout_payl_len) < 0)
        return -1;
    return (r_req_id == req_id) ? 0 : -1;
}

int io_recv(iosched_handle_t *h, uint32_t *out_req_id,
            uint8_t *out_status,
            void *out_payload, uint16_t *inout_payl_len) {
    if (h == NULL || out_req_id == NULL || out_status == NULL) return -1;
    return recv_response(h, out_req_id, out_status, out_payload, inout_payl_len);
}

int io_fd(iosched_handle_t *h) {
    return h ? h->fd : -1;
}

int io_write(iosched_handle_t *h, uint8_t dev, uint16_t value) {
    uint32_t req_id;
    if (io_submit(h, 0x02 /* CMD_WRITE */, dev, 128, 0, &value, 2, &req_id) < 0)
        return -1;

    uint8_t  status;
    uint16_t plen = 2;
    uint8_t  pl[2];
    if (io_wait(h, req_id, &status, pl, &plen) < 0) return -1;
    return (int)status;
}

int io_read(iosched_handle_t *h, uint8_t dev, uint16_t *out_value) {
    if (out_value == NULL) return -1;
    uint32_t req_id;
    if (io_submit(h, 0x01 /* CMD_READ */, dev, 128, 0, NULL, 0, &req_id) < 0)
        return -1;

    uint8_t  status;
    uint16_t plen = 2;
    uint8_t  pl[2] = {0, 0};
    if (io_wait(h, req_id, &status, pl, &plen) < 0) return -1;

    if (status == IPC_STATUS_OK)
        *out_value = (uint16_t)(pl[0] | ((uint16_t)pl[1] << 8));
    return (int)status;
}

int io_get_status(iosched_handle_t *h, iosched_status_t *out) {
    if (h == NULL || out == NULL) return -1;

    ipc_get_status_t req;
    req.header.len  = sizeof(req);
    req.header.type = IPC_GET_STATUS;
    req.header.cid  = h->cid;
    if (write_all(h->fd, &req, sizeof(req)) < 0) return -1;

    ipc_status_report_t rep;
    if (read_exact(h->fd, &rep, sizeof(rep)) < 0) return -1;
    if (rep.header.type != IPC_STATUS_REPORT) return -1;

    out->policy       = rep.pol;
    out->q_len        = rep.q_len;
    out->total_reqs   = rep.total_reqs;
    out->client_cnt   = rep.c_cnt;
    out->avg_wait_ms  = rep.avg_wait;
    return 0;
}
