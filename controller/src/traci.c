/*
 * traci.c — Client TraCI minimale (TCP), big-endian.
 *
 * Implements the TraCI calls used by the gateway, including subscriptions.
 * Responses are checked at protocol level; work buffers have a fixed capacity.
 *
 * Riferimento spec:
 *   https://sumo.dlr.de/docs/TraCI/Protocol.html
 */

#include "traci.h"
#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <limits.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* ---------- codici TraCI rilevanti ---------- */
#define CMD_SIMSTEP                   0x02
#define CMD_CLOSE                     0x7f
#define CMD_GET_TL_VARIABLE           0xa2
#define CMD_SET_TL_VARIABLE           0xc2
#define CMD_GET_LANEAREA_VARIABLE     0xad
#define CMD_GET_VEHICLE_VARIABLE      0xa4
#define CMD_GET_VEHICLETYPE_VARIABLE  0xa5
#define CMD_GET_LANE_VARIABLE         0xa3
/* E2 lane-area subscriptions use 0xdd; 0xd1 is the E3 domain. */
#define CMD_SUBSCRIBE_LANEAREA_VARIABLE 0xdd
#define CMD_SUBSCRIBE_TL_VARIABLE       0xd2

#define RESPONSE_OFFSET               0x10   /* response = cmd + 0x10 */

/* Variabili (sotto-comandi) */
#define VAR_TL_REDYELLOWGREEN         0x20
#define VAR_TL_PHASE_INDEX_SET        0x22   /* set: forza l'indice di fase */
#define VAR_TL_PROGRAM_SET            0x23   /* set: cambia programma attivo */
#define VAR_TL_PHASE_INDEX_GET        0x28   /* get: indice di fase corrente */
#define VAR_TL_PROGRAM_GET            0x29   /* get: id del programma corrente */
#define VAR_LANEAREA_JAM_VEH          0x10
#define VAR_LANE_LENGTH               0x44
#define VAR_ID_LIST                   0x00
#define VAR_VEH_TYPE                  0x4f
#define VAR_VEH_ROAD_ID               0x50
#define VAR_VEH_LANE_ID               0x51
#define VAR_VEH_SPEED                 0x40
#define VAR_VEH_LANEPOS               0x56
#define VAR_VTYPE_VCLASS              0x49

/* Type codes TraCI */
#define TYPE_INTEGER                  0x09
#define TYPE_STRING                   0x0c
#define TYPE_STRINGLIST               0x0e
#define TYPE_DOUBLE                   0x0b

#define BUF_SZ                        16384

struct gl_traci {
    int fd;
    uint64_t timeout_ns;
    uint64_t deadline_ns;
    uint64_t cycle_deadline_ns;
    traci_io_measure_t io_measure;
};

void traci_begin_io_measurement(gl_traci_t *t)
{
    if (t) t->io_measure = (traci_io_measure_t){ .enabled = true };
}

traci_io_measure_t traci_end_io_measurement(gl_traci_t *t)
{
    if (!t || !t->io_measure.enabled) return (traci_io_measure_t){0};
    traci_io_measure_t result = t->io_measure;
    t->io_measure = (traci_io_measure_t){0};
    return result;
}

/* ============================================================
 *  Helpers big-endian per buffer in stile "append"
 * ============================================================ */

typedef struct {
    uint8_t  data[BUF_SZ];
    size_t   len;
    bool     valid;
} buf_t;

static void buf_reset(buf_t *b) { b->len = 0; b->valid = true; }
static bool buf_room(buf_t *b, size_t needed)
{
    if (!b->valid || needed > BUF_SZ - b->len) { b->valid = false; return false; }
    return true;
}
static void buf_u8(buf_t *b, uint8_t value)
{
    if (buf_room(b, 1)) b->data[b->len++] = value;
}
static void buf_u32(buf_t *b, uint32_t value)
{
    if (!buf_room(b, 4)) return;
    for (int shift = 24; shift >= 0; shift -= 8)
        b->data[b->len++] = (uint8_t)(value >> shift);
}
static void buf_dbl(buf_t *b, double value)
{
    if (!buf_room(b, 8)) return;
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    for (int shift = 56; shift >= 0; shift -= 8)
        b->data[b->len++] = (uint8_t)(bits >> shift);
}
static void buf_str(buf_t *b, const char *text)
{
    if (!text) { b->valid = false; return; }
    size_t length = strnlen(text, BUF_SZ);
    if (length == BUF_SZ || !buf_room(b, 4 + length)) { b->valid = false; return; }
    buf_u32(b, (uint32_t)length);
    memcpy(b->data + b->len, text, length);
    b->len += length;
}

/* Confeziona "cmd_len | cmd_id | payload" come singolo comando TraCI. */
static void cmd_prepend_header(buf_t *body, uint8_t cmd_id, buf_t *out)
{
    /* 1 byte length se la dimensione totale del cmd entra in 255, altrimenti
     * 1 byte = 0 + uint32 extended length. */
    size_t total = 1 /*cmd_len*/ + 1 /*cmd_id*/ + body->len;
    buf_reset(out);
    if (!body->valid || !buf_room(out, body->len + 6)) return;
    if (total <= 0xff) {
        buf_u8(out, (uint8_t)total);
    } else {
        buf_u8(out, 0);
        buf_u32(out, (uint32_t)(total + 4));
    }
    buf_u8(out, cmd_id);
    memcpy(&out->data[out->len], body->data, body->len);
    out->len += body->len;
}

/* ============================================================
 *  Socket I/O con length prefix
 * ============================================================ */

static uint64_t monotonic_ns(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
}

static int invalidate(gl_traci_t *t)
{
    int saved = errno;
    if (t->fd >= 0) { close(t->fd); t->fd = -1; }
    errno = saved;
    return -1;
}

/* One absolute deadline covers sending and the complete reply, including
 * partial reads. Poll timeouts are failure budgets, not actuation guarantees. */
static int wait_ready(int fd, short events, uint64_t deadline)
{
    for (;;) {
        uint64_t now = monotonic_ns();
        if (now >= deadline) { errno = ETIMEDOUT; return -1; }
        uint64_t ms = (deadline - now + 999999ULL) / 1000000ULL;
        struct pollfd item = { .fd = fd, .events = events };
        int rc = poll(&item, 1, ms > INT_MAX ? INT_MAX : (int)ms);
        if (rc > 0) {
            if (monotonic_ns() >= deadline) { errno = ETIMEDOUT; return -1; }
            if (item.revents & events) return 0;
            errno = ECONNRESET;
            return -1;
        }
        if (rc < 0 && errno != EINTR) return -1;
    }
}

static int io_transfer(gl_traci_t *t, void *buffer, size_t length, bool sending)
{
    uint8_t *bytes = buffer;
    while (length > 0) {
        uint64_t began = t->io_measure.enabled ? monotonic_ns() : 0;
        int ready = wait_ready(t->fd, sending ? POLLOUT : POLLIN, t->deadline_ns);
        if (t->io_measure.enabled) {
            int saved_errno = errno;
            t->io_measure.wait_ns += monotonic_ns() - began;
            ++t->io_measure.wait_calls;
            errno = saved_errno;
        }
        if (ready < 0)
            return invalidate(t);
        int flags = 0;
#ifdef MSG_NOSIGNAL
        if (sending) flags = MSG_NOSIGNAL;
#endif
        began = t->io_measure.enabled ? monotonic_ns() : 0;
        ssize_t n = sending ? send(t->fd, bytes, length, flags)
                            : recv(t->fd, bytes, length, 0);
        if (t->io_measure.enabled) {
            int saved_errno = errno;
            uint64_t elapsed = monotonic_ns() - began;
            if (sending) {
                t->io_measure.send_ns += elapsed;
                ++t->io_measure.send_calls;
                if (n > 0) t->io_measure.bytes_sent += (uint64_t)n;
            } else {
                t->io_measure.receive_ns += elapsed;
                ++t->io_measure.receive_calls;
                if (n > 0) t->io_measure.bytes_received += (uint64_t)n;
            }
            errno = saved_errno;
        }
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (n <= 0) { if (n == 0) errno = ECONNRESET; return invalidate(t); }
        bytes += n;
        length -= (size_t)n;
    }
    if (monotonic_ns() >= t->deadline_ns) { errno = ETIMEDOUT; return invalidate(t); }
    return 0;
}

static int send_one_command(gl_traci_t *t, const buf_t *cmd)
{
    if (!t || t->fd < 0 || !cmd->valid || cmd->len > BUF_SZ) { errno = ENOTCONN; return -1; }
    t->deadline_ns = monotonic_ns() + t->timeout_ns;
    if (t->cycle_deadline_ns && t->cycle_deadline_ns < t->deadline_ns)
        t->deadline_ns = t->cycle_deadline_ns;
    uint8_t packet[BUF_SZ + 4];
    uint32_t total = (uint32_t)(cmd->len + 4);
    packet[0] = (uint8_t)(total >> 24);
    packet[1] = (uint8_t)(total >> 16);
    packet[2] = (uint8_t)(total >> 8);
    packet[3] = (uint8_t)total;
    memcpy(packet + 4, cmd->data, cmd->len);
    return io_transfer(t, packet, total, true);
}

static uint32_t read_u32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16)
         | ((uint32_t)bytes[2] << 8) | bytes[3];
}

static int recv_one_response(gl_traci_t *t, buf_t *out)
{
    uint8_t header[4];
    if (io_transfer(t, header, sizeof header, false) < 0) return -1;
    uint32_t total = read_u32(header);
    if (total < 4 || total - 4 > BUF_SZ) { errno = EMSGSIZE; return invalidate(t); }
    out->len = total - 4;
    return io_transfer(t, out->data, out->len, false);
}

/* Every command length includes its short/extended header. */
static int block_bounds(const buf_t *b, size_t *offset, size_t *end)
{
    size_t start = *offset;
    if (start >= b->len) return -1;
    uint32_t size = b->data[(*offset)++];
    if (size == 0) {
        if (b->len - *offset < 4) return -1;
        size = read_u32(b->data + *offset);
        *offset += 4;
    }
    if (size > b->len - start || size < *offset - start + 1) return -1;
    *end = start + size;
    return 0;
}

/* Verifica che lo "status block" della risposta indichi RESULT_TYPE_OK (0x00).
 *
 * Layout di uno status block:
 *   [uint8 status_len][uint8 cmd_id][uint8 result_type]
 *   [uint32 desc_len][desc bytes]
 *
 * Ritorna l'offset del primo byte successivo allo status block, o -1 in caso
 * di errore. */
static int parse_status_block(const buf_t *b, uint8_t expected_cmd)
{
    size_t i = 0, end;
    if (block_bounds(b, &i, &end) < 0 || end - i < 6) return -1;
    if (b->data[i++] != expected_cmd || b->data[i++] != 0) return -1;
    uint32_t length = read_u32(b->data + i);
    i += 4;
    return length == end - i ? (int)end : -1;
}

static gl_traci_t *connect_before(const char *host, int port, uint64_t deadline)
{
    if (port < 1 || port > 65535) { errno = EINVAL; return NULL; }
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return NULL;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) { close(fd); return NULL; }
#ifdef SO_NOSIGPIPE
    int enabled = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof enabled) < 0) {
        close(fd); return NULL;
    }
#endif
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) { close(fd); return NULL; }
    int rc = connect(fd, (struct sockaddr *)&address, sizeof address);
    if (rc < 0 && errno == EINPROGRESS) {
        rc = wait_ready(fd, POLLOUT, deadline);
        int error = 0;
        socklen_t length = sizeof error;
        if (rc == 0 && (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0 || error)) {
            if (error) errno = error;
            rc = -1;
        }
    }
    if (rc < 0) { close(fd); return NULL; }
    gl_traci_t *t = calloc(1, sizeof *t);
    if (!t) { close(fd); return NULL; }
    t->fd = fd;
    t->timeout_ns = GL_TRACI_REQUEST_TIMEOUT_NS;
    return t;
}

gl_traci_t *traci_connect(const char *host, int port)
{
    return connect_before(host, port, monotonic_ns() + GL_TRACI_REQUEST_TIMEOUT_NS);
}

gl_traci_t *traci_connect_retry(const char *host, int port, double timeout_s)
{
    if (!isfinite(timeout_s) || timeout_s <= 0 || timeout_s > 3600) return NULL;
    uint64_t deadline = monotonic_ns() + (uint64_t)(timeout_s * 1e9);
    while (monotonic_ns() < deadline) {
        gl_traci_t *t = connect_before(host, port, deadline);
        if (t) return t;
        uint64_t now = monotonic_ns();
        if (now >= deadline) break;
        uint64_t delay_ns = deadline - now;
        if (delay_ns > 200000000ULL) delay_ns = 200000000ULL;
        struct timespec delay = { .tv_sec = 0, .tv_nsec = (long)delay_ns };
        nanosleep(&delay, NULL);
    }
    return NULL;
}

int traci_set_timeout_ms(gl_traci_t *t, unsigned timeout_ms)
{
    if (!t || timeout_ms < 1 || timeout_ms > 60000) return -1;
    t->timeout_ns = (uint64_t)timeout_ms * 1000000ULL;
    return 0;
}

void traci_set_cycle_deadline(gl_traci_t *t, uint64_t deadline_ns)
{
    if (t) t->cycle_deadline_ns = deadline_ns;
}

bool traci_connected(const gl_traci_t *t) { return t && t->fd >= 0; }

void traci_close(gl_traci_t *t)
{
    if (!t) return;
    if (t->fd >= 0) {
        t->cycle_deadline_ns = 0;
        buf_t body, cmd;
        buf_reset(&body);
        cmd_prepend_header(&body, CMD_CLOSE, &cmd);
        (void)send_one_command(t, &cmd);
        if (t->fd >= 0) close(t->fd);
    }
    free(t);
}

/* Helper: GET su un cmd-id arbitrario (variable byte + object id stringa). */
static int generic_get(gl_traci_t *t, uint8_t get_cmd, uint8_t var,
                       const char *obj_id, buf_t *resp_value_out)
{
    buf_t body, cmd, resp;
    buf_reset(&body);
    buf_u8(&body, var);
    buf_str(&body, obj_id);
    cmd_prepend_header(&body, get_cmd, &cmd);
    if (send_one_command(t, &cmd) < 0) return -1;
    if (recv_one_response(t, &resp) < 0) return -1;

    int off = parse_status_block(&resp, get_cmd);
    if (off < 0) return -1;

    size_t i = (size_t)off, end;
    if (block_bounds(&resp, &i, &end) < 0 || end != resp.len || end - i < 6) return -1;
    if (resp.data[i++] != (uint8_t)(get_cmd + RESPONSE_OFFSET) || resp.data[i++] != var)
        return -1;
    uint32_t length = read_u32(resp.data + i);
    i += 4;
    if (length > end - i || length != strlen(obj_id) || memcmp(resp.data + i, obj_id, length))
        return -1;
    i += length;
    resp_value_out->len = end - i;
    memcpy(resp_value_out->data, resp.data + i, end - i);
    return 0;
}

int traci_get_tl_state(gl_traci_t *t, const char *tl_id,
                       char *buf, size_t buf_size)
{
    buf_t val;
    if (generic_get(t, CMD_GET_TL_VARIABLE, VAR_TL_REDYELLOWGREEN, tl_id, &val) < 0)
        return -1;
    if (!buf || buf_size == 0 || val.len < 5 || val.data[0] != TYPE_STRING) return -1;
    uint32_t length = read_u32(val.data + 1);
    if (length != val.len - 5 || length >= buf_size) return -1;
    memcpy(buf, val.data + 5, length);
    buf[length] = '\0';
    return 0;
}

int traci_set_tl_state(gl_traci_t *t, const char *tl_id, const char *state)
{
    buf_t body, cmd, resp;
    buf_reset(&body);
    buf_u8 (&body, VAR_TL_REDYELLOWGREEN);
    buf_str(&body, tl_id);
    buf_u8 (&body, TYPE_STRING);
    buf_str(&body, state);
    cmd_prepend_header(&body, CMD_SET_TL_VARIABLE, &cmd);
    if (send_one_command(t, &cmd) < 0) return -1;
    if (recv_one_response(t, &resp) < 0) return -1;
    if (parse_status_block(&resp, CMD_SET_TL_VARIABLE) < 0) return -1;
    return 0;
}

int traci_set_tl_program(gl_traci_t *t, const char *tl_id, const char *program_id)
{
    buf_t body, cmd, resp;
    buf_reset(&body);
    buf_u8 (&body, VAR_TL_PROGRAM_SET);
    buf_str(&body, tl_id);
    buf_u8 (&body, TYPE_STRING);
    buf_str(&body, program_id);
    cmd_prepend_header(&body, CMD_SET_TL_VARIABLE, &cmd);
    if (send_one_command(t, &cmd) < 0) return -1;
    if (recv_one_response(t, &resp) < 0) return -1;
    if (parse_status_block(&resp, CMD_SET_TL_VARIABLE) < 0) return -1;
    return 0;
}

int traci_set_tl_phase(gl_traci_t *t, const char *tl_id, int phase_idx)
{
    buf_t body, cmd, resp;
    buf_reset(&body);
    buf_u8 (&body, VAR_TL_PHASE_INDEX_SET);
    buf_str(&body, tl_id);
    buf_u8 (&body, TYPE_INTEGER);
    buf_u32(&body, (uint32_t)phase_idx);
    cmd_prepend_header(&body, CMD_SET_TL_VARIABLE, &cmd);
    if (send_one_command(t, &cmd) < 0) return -1;
    if (recv_one_response(t, &resp) < 0) return -1;
    if (parse_status_block(&resp, CMD_SET_TL_VARIABLE) < 0) return -1;
    return 0;
}

/* ============================================================
 *   Helpers: estrazione di valori scalari dal blocco "value"
 *   restituito da generic_get(). Layout del blocco:
 *     [uint8 type][payload]
 *   dove payload dipende dal type:
 *     TYPE_STRING     [uint32 len][bytes...]
 *     TYPE_STRINGLIST [uint32 count]([uint32 len][bytes...]) x count
 *     TYPE_INTEGER    [int32 BE]
 *     TYPE_DOUBLE     [float64 BE]
 * ============================================================ */

static int val_to_string(const buf_t *val, char *buf, size_t buf_size)
{
    if (!buf || !buf_size || val->len < 5 || val->data[0] != TYPE_STRING) return -1;
    uint32_t length = read_u32(val->data + 1);
    if (length != val->len - 5 || length >= buf_size) return -1;
    memcpy(buf, val->data + 5, length);
    buf[length] = '\0';
    return 0;
}

int traci_get_tl_program(gl_traci_t *t, const char *id, char *out, size_t size)
{
    buf_t value;
    if (generic_get(t, CMD_GET_TL_VARIABLE, VAR_TL_PROGRAM_GET, id, &value) < 0) return -1;
    return val_to_string(&value, out, size);
}

static int val_to_double(const buf_t *val, double *out)
{
    if (val->len < 1 + 8) return -1;
    if (val->data[0] != TYPE_DOUBLE) return -1;
    union { uint64_t u; double d; } x = { .u = 0 };
    for (int i = 0; i < 8; ++i)
        x.u = (x.u << 8) | val->data[1 + i];
    *out = x.d;
    return 0;
}

static int val_to_stringlist(const buf_t *val,
                             char ids[][TRACI_MAX_ID_LEN], int max,
                             int *out_count)
{
    *out_count = 0;
    if (val->len < 5 || val->data[0] != TYPE_STRINGLIST) return -1;
    uint32_t count = read_u32(val->data + 1);
    if (count > (uint32_t)max) { errno = EOVERFLOW; return -1; }
    size_t i = 5;
    for (uint32_t k = 0; k < count; ++k) {
        if (val->len - i < 4) return -1;
        uint32_t length = read_u32(val->data + i);
        i += 4;
        if (length >= TRACI_MAX_ID_LEN || length > val->len - i) return -1;
        memcpy(ids[k], val->data + i, length);
        ids[k][length] = '\0';
        i += length;
    }
    if (i != val->len) return -1;
    *out_count = (int)count;
    return 0;
}

/* ============================================================
 *   Vehicle / VehicleType
 * ============================================================ */

int traci_get_vehicle_ids(gl_traci_t *t,
                          char ids[][TRACI_MAX_ID_LEN], int *count)
{
    *count = 0;
    buf_t val;
    /* Quando si interroga la "lista globale" con VAR_ID_LIST, l'object id
     * deve essere stringa vuota. */
    if (generic_get(t, CMD_GET_VEHICLE_VARIABLE, VAR_ID_LIST, "", &val) < 0)
        return -1;
    return val_to_stringlist(&val, ids, TRACI_MAX_IDS, count);
}

int traci_get_vehicle_type(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size)
{
    buf_t val;
    if (generic_get(t, CMD_GET_VEHICLE_VARIABLE, VAR_VEH_TYPE, veh_id, &val) < 0)
        return -1;
    return val_to_string(&val, buf, buf_size);
}

int traci_get_vehicle_road(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size)
{
    buf_t val;
    if (generic_get(t, CMD_GET_VEHICLE_VARIABLE, VAR_VEH_ROAD_ID, veh_id, &val) < 0)
        return -1;
    return val_to_string(&val, buf, buf_size);
}

int traci_get_vehicle_lane(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size)
{
    buf_t val;
    if (generic_get(t, CMD_GET_VEHICLE_VARIABLE, VAR_VEH_LANE_ID, veh_id, &val) < 0)
        return -1;
    return val_to_string(&val, buf, buf_size);
}

int traci_get_vehicle_lanepos(gl_traci_t *t, const char *veh_id, double *out)
{
    buf_t val;
    if (generic_get(t, CMD_GET_VEHICLE_VARIABLE, VAR_VEH_LANEPOS, veh_id, &val) < 0)
        return -1;
    return val_to_double(&val, out);
}

int traci_get_lane_length(gl_traci_t *t, const char *lane_id, double *out)
{
    buf_t val;
    if (generic_get(t, CMD_GET_LANE_VARIABLE, VAR_LANE_LENGTH, lane_id, &val) < 0)
        return -1;
    return val_to_double(&val, out);
}

int traci_get_vehicle_speed(gl_traci_t *t, const char *veh_id, double *out)
{
    buf_t val;
    if (generic_get(t, CMD_GET_VEHICLE_VARIABLE, VAR_VEH_SPEED, veh_id, &val) < 0)
        return -1;
    return val_to_double(&val, out);
}

int traci_get_vtype_class(gl_traci_t *t, const char *vtype_id,
                          char *buf, size_t buf_size)
{
    buf_t val;
    if (generic_get(t, CMD_GET_VEHICLETYPE_VARIABLE, VAR_VTYPE_VCLASS, vtype_id, &val) < 0)
        return -1;
    return val_to_string(&val, buf, buf_size);
}

/* ============================================================
 *   Subscription
 * ============================================================ */

static int subscribe_int_variable(gl_traci_t *t, uint8_t sub_cmd,
                                  const char *obj_id, uint8_t var_id)
{
    buf_t body, cmd, resp;
    buf_reset(&body);
    buf_dbl(&body, 0.0);                /* begin: subito */
    buf_dbl(&body, 86400.0 * 365.0);    /* end: praticamente "per sempre" */
    buf_str(&body, obj_id);
    buf_u8 (&body, 1);                   /* una sola variabile */
    buf_u8 (&body, var_id);
    cmd_prepend_header(&body, sub_cmd, &cmd);
    if (send_one_command(t, &cmd) < 0) return -1;
    if (recv_one_response(t, &resp) < 0) return -1;
    if (parse_status_block(&resp, sub_cmd) < 0) return -1;
    return 0;
}

int traci_subscribe_tl_phase(gl_traci_t *t, const char *tl_id)
{
    return subscribe_int_variable(t, CMD_SUBSCRIBE_TL_VARIABLE, tl_id,
                                  VAR_TL_PHASE_INDEX_GET);
}

int traci_subscribe_lanearea_jam(gl_traci_t *t, const char *det_id)
{
    return subscribe_int_variable(t, CMD_SUBSCRIBE_LANEAREA_VARIABLE, det_id,
                                  VAR_LANEAREA_JAM_VEH);
}

/* Decode complete SIMSTEP subscription frames. Count and TYPE_INTEGER
 * values are exactly four bytes; command framing may be short or extended. */
int traci_simulation_step_ex(gl_traci_t *t, double target_time_s,
                             traci_sub_int_t *out, int max_out, int *out_count)
{
    if (!out_count) return -1;
    *out_count = 0;
    if (!out || max_out < 0) return -1;
    buf_t body, cmd, resp;
    buf_reset(&body);
    buf_dbl(&body, target_time_s);
    cmd_prepend_header(&body, CMD_SIMSTEP, &cmd);
    if (send_one_command(t, &cmd) < 0 || recv_one_response(t, &resp) < 0) return -1;
    int offset = parse_status_block(&resp, CMD_SIMSTEP);
    if (offset < 0) return -1;
    size_t i = (size_t)offset;
    if (resp.len - i < 4) return -1;
    uint32_t count = read_u32(resp.data + i);
    i += 4;
    if (count > (uint32_t)max_out) return -1;
    int accepted = 0;
    for (uint32_t k = 0; k < count; ++k) {
        size_t end;
        if (block_bounds(&resp, &i, &end) < 0 || end - i < 6) goto invalid;
        uint8_t domain_id = resp.data[i++];
        int domain = domain_id == 0xe2 ? TRACI_DOMAIN_TL :
                     domain_id == 0xed ? TRACI_DOMAIN_LANEAREA : 0;
        if (!domain) goto invalid;
        uint32_t length = read_u32(resp.data + i);
        i += 4;
        if (length >= TRACI_MAX_ID_LEN || length > end - i || end - i - length < 4)
            goto invalid;
        traci_sub_int_t value = { .domain = domain };
        memcpy(value.object_id, resp.data + i, length);
        value.object_id[length] = '\0';
        i += length;
        if (resp.data[i++] != 1) goto invalid;
        uint8_t variable = resp.data[i++];
        uint8_t status = resp.data[i++];
        if (variable != (domain == TRACI_DOMAIN_TL ? VAR_TL_PHASE_INDEX_GET : VAR_LANEAREA_JAM_VEH))
            goto invalid;
        uint8_t type = resp.data[i++];
        if (status != 0) {
            if (type != TYPE_STRING || end - i < 4) goto invalid;
            uint32_t error_length = read_u32(resp.data + i);
            i += 4;
            if (error_length != end - i) goto invalid;
            i = end;
            continue; /* Missing result remains visible to the gateway. */
        }
        if (type != TYPE_INTEGER || end - i != 4) goto invalid;
        uint32_t bits = read_u32(resp.data + i);
        int32_t signed_value;
        memcpy(&signed_value, &bits, sizeof signed_value);
        value.value = signed_value;
        for (int n = 0; n < accepted; ++n)
            if (out[n].domain == domain && strcmp(out[n].object_id, value.object_id) == 0)
                goto invalid;
        out[accepted++] = value;
        i = end;
    }
    if (i != resp.len) goto invalid;
    *out_count = accepted;
    return 0;
invalid:
    *out_count = 0;
    errno = EPROTO;
    return -1;
}
