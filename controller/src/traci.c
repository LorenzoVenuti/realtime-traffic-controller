/*
 * traci.c — minimal TraCI client (TCP, big-endian).
 *
 * Implements the subset of TraCI the controller needs, and no more.
 *
 * Known limits, accepted deliberately:
 *   - error handling stops at the status code; there is no granular recovery
 *     per command, because the caller's response to any failure is the same:
 *     mark the data stale and try again next cycle;
 *   - working buffers are fixed size, which is what keeps this allocation-free
 *     on the real-time path.
 *
 * Protocol reference:
 *   https://sumo.dlr.de/docs/TraCI/Protocol.html
 *
 * Parts of the wire format below were established by byte-level inspection of a
 * real SUMO response rather than from the documentation, and those places say
 * so explicitly.
 */

#include "traci.h"
#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* ---------- relevant TraCI codes ---------- */
#define CMD_SIMSTEP                   0x02
#define CMD_CLOSE                     0x7f
#define CMD_GET_TL_VARIABLE           0xa2
#define CMD_SET_TL_VARIABLE           0xc2
#define CMD_GET_LANEAREA_VARIABLE     0xad
#define CMD_GET_VEHICLE_VARIABLE      0xa4
#define CMD_GET_VEHICLETYPE_VARIABLE  0xa5
#define CMD_GET_LANE_VARIABLE         0xa3
/* The documentation lists 0xd1 for the lane area subscription, but on the SUMO
 * build used here 0xd1 subscribes the multi-entry-exit (E3) domain, which is a
 * different domain from lane area (E2). The rule that actually holds on this
 * version is SUBSCRIBE = GET + 0x30, confirmed both for traffic lights
 * (0xa2 -> 0xd2, working) and for lane areas below (0xad -> 0xdd). */
#define CMD_SUBSCRIBE_LANEAREA_VARIABLE 0xdd
#define CMD_SUBSCRIBE_TL_VARIABLE       0xd2

#define RESPONSE_OFFSET               0x10   /* response = cmd + 0x10 */

/* Variables (sub-commands) */
#define VAR_TL_REDYELLOWGREEN         0x20
#define VAR_TL_PHASE_INDEX_SET        0x22   /* set: force the phase index */
#define VAR_TL_PROGRAM_SET            0x23   /* set: switch active program */
#define VAR_TL_PHASE_INDEX_GET        0x28   /* get: current phase index */
#define VAR_TL_PROGRAM_GET            0x29   /* get: current program id */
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
};

/* ============================================================
 *  Big-endian append-style buffer helpers
 * ============================================================ */

typedef struct {
    uint8_t  data[BUF_SZ];
    size_t   len;
} buf_t;

static void buf_reset(buf_t *b)               { b->len = 0; }
static void buf_u8 (buf_t *b, uint8_t  v)     { b->data[b->len++] = v; }
static void buf_u32(buf_t *b, uint32_t v)
{
    b->data[b->len++] = (uint8_t)(v >> 24);
    b->data[b->len++] = (uint8_t)(v >> 16);
    b->data[b->len++] = (uint8_t)(v >>  8);
    b->data[b->len++] = (uint8_t)(v      );
}
static void buf_dbl(buf_t *b, double v)
{
    /* IEEE 754 binary64, big-endian (network) */
    union { double d; uint64_t u; } x = { .d = v };
    for (int i = 7; i >= 0; --i) b->data[b->len++] = (uint8_t)(x.u >> (i * 8));
}
static void buf_str(buf_t *b, const char *s)
{
    uint32_t n = (uint32_t)strlen(s);
    buf_u32(b, n);
    memcpy(&b->data[b->len], s, n);
    b->len += n;
}

/* Wrap "cmd_len | cmd_id | payload" as a single TraCI command. */
static void cmd_prepend_header(buf_t *body, uint8_t cmd_id, buf_t *out)
{
    /* One length byte if the whole command fits in 255, otherwise a zero byte
     * followed by a uint32 extended length. */
    size_t total = 1 /*cmd_len*/ + 1 /*cmd_id*/ + body->len;
    buf_reset(out);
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
 *  Length-prefixed socket I/O
 * ============================================================ */

static int io_send_all(int fd, const void *buf, size_t n)
{
    const uint8_t *p = buf;
    while (n > 0) {
        ssize_t k = send(fd, p, n, 0);
        if (k < 0) { if (errno == EINTR) continue; return -1; }
        p += k; n -= (size_t)k;
    }
    return 0;
}

static int io_recv_all(int fd, void *buf, size_t n)
{
    uint8_t *p = buf;
    while (n > 0) {
        ssize_t k = recv(fd, p, n, 0);
        if (k < 0) { if (errno == EINTR) continue; return -1; }
        if (k == 0) return -1;   /* peer closed the connection */
        p += k; n -= (size_t)k;
    }
    return 0;
}

/* Send [int32 total_len][cmd...], where total_len counts its own four bytes. */
static int send_one_command(gl_traci_t *t, const buf_t *cmd)
{
    uint8_t hdr[4];
    uint32_t total = (uint32_t)(cmd->len + 4);
    hdr[0] = (uint8_t)(total >> 24);
    hdr[1] = (uint8_t)(total >> 16);
    hdr[2] = (uint8_t)(total >>  8);
    hdr[3] = (uint8_t)(total      );
    if (io_send_all(t->fd, hdr, 4) < 0)            return -1;
    if (io_send_all(t->fd, cmd->data, cmd->len) < 0) return -1;
    return 0;
}

/* Receive a whole TraCI response, leaving the blob (without the int32) in out. */
static int recv_one_response(gl_traci_t *t, buf_t *out)
{
    uint8_t hdr[4];
    if (io_recv_all(t->fd, hdr, 4) < 0) return -1;
    uint32_t total = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16)
                   | ((uint32_t)hdr[2] <<  8) |  (uint32_t)hdr[3];
    if (total < 4 || total - 4 > BUF_SZ) return -1;
    out->len = total - 4;
    if (io_recv_all(t->fd, out->data, out->len) < 0) return -1;
    return 0;
}

/* Check that the response's status block says RESULT_TYPE_OK (0x00).
 *
 * Status block layout:
 *   [uint8 status_len][uint8 cmd_id][uint8 result_type]
 *   [uint32 desc_len][desc bytes]
 *
 * Returns the offset of the first byte after the status block, or -1 on error. */
static int parse_status_block(const buf_t *b, uint8_t expected_cmd)
{
    if (b->len < 7) return -1;
    size_t i = 0;
    uint8_t st_len  = b->data[i++];
    uint8_t cmd_id  = b->data[i++];
    uint8_t result  = b->data[i++];
    (void)st_len;
    if (cmd_id != expected_cmd) return -1;
    if (result != 0x00)        return -1;
    /* description string (length-prefixed) */
    if (b->len < i + 4) return -1;
    uint32_t desc_len = ((uint32_t)b->data[i] << 24) | ((uint32_t)b->data[i+1] << 16)
                      | ((uint32_t)b->data[i+2] << 8) |  (uint32_t)b->data[i+3];
    i += 4 + desc_len;
    if (i > b->len) return -1;
    return (int)i;
}

/* ============================================================
 *  Public API
 * ============================================================ */

gl_traci_t *traci_connect(const char *host, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return NULL;

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) { close(fd); return NULL; }

    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        close(fd);
        return NULL;
    }

    gl_traci_t *t = calloc(1, sizeof *t);
    if (!t) { close(fd); return NULL; }
    t->fd = fd;
    return t;
}

gl_traci_t *traci_connect_retry(const char *host, int port, double timeout_s)
{
    const struct timespec delay = { 0, 200L * 1000L * 1000L };  /* 200 ms */
    double waited = 0.0;
    for (;;) {
        gl_traci_t *t = traci_connect(host, port);
        if (t) return t;
        if (waited >= timeout_s) return NULL;
        nanosleep(&delay, NULL);
        waited += 0.2;
    }
}

void traci_close(gl_traci_t *t)
{
    if (!t) return;
    /* attempt a clean CLOSE */
    buf_t body, cmd;
    buf_reset(&body);
    cmd_prepend_header(&body, CMD_CLOSE, &cmd);
    (void)send_one_command(t, &cmd);
    close(t->fd);
    free(t);
}

int traci_simulation_step(gl_traci_t *t, double target_time_s)
{
    buf_t body, cmd, resp;
    buf_reset(&body);
    buf_dbl(&body, target_time_s);
    cmd_prepend_header(&body, CMD_SIMSTEP, &cmd);
    if (send_one_command(t, &cmd) < 0) return -1;
    if (recv_one_response(t, &resp) < 0) return -1;
    if (parse_status_block(&resp, CMD_SIMSTEP) < 0) return -1;
    return 0;
}

/* GET against an arbitrary command id: variable byte plus object id string. */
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

    /* Then the response command:
     *   [cmd_len][resp_cmd_id][var][obj_id_str][value_type][value].
     * If it exceeds 255 bytes SUMO uses the extended length form,
     * [0x00][uint32 len][resp_cmd_id]..., which happens with long id lists. */
    if ((size_t)off >= resp.len) return -1;
    size_t i = (size_t)off;
    uint8_t resp_cmd_len = resp.data[i++];
    if (resp_cmd_len == 0) {
        if (i + 4 > resp.len) return -1;
        i += 4;   /* skip the uint32 extended length */
    }
    if (i >= resp.len) return -1;
    uint8_t resp_cmd_id  = resp.data[i++];
    if (resp_cmd_id != (uint8_t)(get_cmd + RESPONSE_OFFSET)) return -1;
    uint8_t resp_var     = resp.data[i++]; (void)resp_var;

    /* skip object id string */
    if (i + 4 > resp.len) return -1;
    uint32_t slen = ((uint32_t)resp.data[i] << 24) | ((uint32_t)resp.data[i+1] << 16)
                  | ((uint32_t)resp.data[i+2] << 8) |  (uint32_t)resp.data[i+3];
    i += 4 + slen;
    if (i > resp.len) return -1;

    /* Copy the value block (type + payload) into the output buffer */
    resp_value_out->len = resp.len - i;
    memcpy(resp_value_out->data, &resp.data[i], resp_value_out->len);
    return 0;
}

int traci_get_tl_state(gl_traci_t *t, const char *tl_id,
                       char *buf, size_t buf_size)
{
    buf_t val;
    if (generic_get(t, CMD_GET_TL_VARIABLE, VAR_TL_REDYELLOWGREEN, tl_id, &val) < 0)
        return -1;
    if (val.len < 1 + 4) return -1;
    if (val.data[0] != TYPE_STRING) return -1;
    uint32_t slen = ((uint32_t)val.data[1] << 24) | ((uint32_t)val.data[2] << 16)
                  | ((uint32_t)val.data[3] << 8)  |  (uint32_t)val.data[4];
    if (slen + 5 > val.len) return -1;
    size_t copy = slen < buf_size - 1 ? slen : buf_size - 1;
    memcpy(buf, &val.data[5], copy);
    buf[copy] = '\0';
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

int traci_get_tl_phase(gl_traci_t *t, const char *tl_id, int *out)
{
    buf_t val;
    if (generic_get(t, CMD_GET_TL_VARIABLE, VAR_TL_PHASE_INDEX_GET, tl_id, &val) < 0)
        return -1;
    if (val.len < 5) return -1;
    if (val.data[0] != TYPE_INTEGER) return -1;
    int32_t v = ((int32_t)val.data[1] << 24) | ((int32_t)val.data[2] << 16)
              | ((int32_t)val.data[3] << 8)  |  (int32_t)val.data[4];
    *out = (int)v;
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

int traci_get_jam_vehicles(gl_traci_t *t, const char *det_id, int *out)
{
    buf_t val;
    if (generic_get(t, CMD_GET_LANEAREA_VARIABLE, VAR_LANEAREA_JAM_VEH, det_id, &val) < 0)
        return -1;
    if (val.len < 5) return -1;
    if (val.data[0] != TYPE_INTEGER) return -1;
    int32_t v = ((int32_t)val.data[1] << 24) | ((int32_t)val.data[2] << 16)
              | ((int32_t)val.data[3] << 8)  |  (int32_t)val.data[4];
    *out = (int)v;
    return 0;
}

/* ============================================================
 *   Extracting scalar values from the "value" block returned by generic_get().
 *   Block layout:
 *     [uint8 type][payload]
 *   where payload depends on the type:
 *     TYPE_STRING     [uint32 len][bytes...]
 *     TYPE_STRINGLIST [uint32 count]([uint32 len][bytes...]) x count
 *     TYPE_INTEGER    [int32 BE]
 *     TYPE_DOUBLE     [float64 BE]
 * ============================================================ */

static int val_to_string(const buf_t *val, char *buf, size_t buf_size)
{
    if (val->len < 1 + 4) return -1;
    if (val->data[0] != TYPE_STRING) return -1;
    uint32_t slen = ((uint32_t)val->data[1] << 24) | ((uint32_t)val->data[2] << 16)
                  | ((uint32_t)val->data[3] <<  8) |  (uint32_t)val->data[4];
    if (slen + 5 > val->len) return -1;
    size_t copy = (size_t)slen < buf_size - 1 ? (size_t)slen : buf_size - 1;
    memcpy(buf, &val->data[5], copy);
    buf[copy] = '\0';
    return 0;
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
    if (val->len < 1 + 4) return -1;
    if (val->data[0] != TYPE_STRINGLIST) return -1;
    size_t i = 1;
    uint32_t count = ((uint32_t)val->data[i] << 24) | ((uint32_t)val->data[i+1] << 16)
                   | ((uint32_t)val->data[i+2] << 8) |  (uint32_t)val->data[i+3];
    i += 4;
    int n = 0;
    for (uint32_t k = 0; k < count; ++k) {
        if (i + 4 > val->len) return -1;
        uint32_t slen = ((uint32_t)val->data[i] << 24) | ((uint32_t)val->data[i+1] << 16)
                      | ((uint32_t)val->data[i+2] << 8) |  (uint32_t)val->data[i+3];
        i += 4;
        if (i + slen > val->len) return -1;
        if (n < max) {
            size_t copy = slen < TRACI_MAX_ID_LEN - 1 ? slen : TRACI_MAX_ID_LEN - 1;
            memcpy(ids[n], &val->data[i], copy);
            ids[n][copy] = '\0';
            n++;
        }
        i += slen;
    }
    *out_count = n;
    return 0;
}

/* ============================================================
 *   Vehicle / VehicleType
 * ============================================================ */

int traci_get_vehicle_ids(gl_traci_t *t,
                          char ids[][TRACI_MAX_ID_LEN], int *count)
{
    buf_t val;
    /* Querying the global list with VAR_ID_LIST requires an empty object id. */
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
    buf_dbl(&body, 0.0);                /* begin: immediately */
    buf_dbl(&body, 86400.0 * 365.0);    /* end: effectively never */
    buf_str(&body, obj_id);
    buf_u8 (&body, 1);                   /* exactly one variable */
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

/* Layout of a generic response command block, used both for the return value of
 * a GET and for every subscription notification:
 *
 *   [uint8 len]                  len != 0: the block occupies exactly 'len'
 *                                bytes counting from this byte;
 *   [uint8 0][uint32 ext_len]    first byte 0: extended length, the block
 *                                occupies 'ext_len' bytes counting from that
 *                                initial zero — the same convention
 *                                cmd_prepend_header uses when sending.
 *   [uint8 cmd_id][payload...]
 *
 * A subscription notification payload is:
 *   [object_id string][uint8 var_count]
 *   then var_count times: [uint8 var_id][uint8 status][if status == OK:
 *   uint8 value_type + value — 8 bytes even for TYPE_INTEGER, not 4 as in GET
 *   responses; see the note inside traci_simulation_step_ex]
 *
 * Between the SIMSTEP status block and the first notification there is an
 * 8-byte header, also described below.
 */
int traci_simulation_step_ex(gl_traci_t *t, double target_time_s,
                             traci_sub_int_t *out, int max_out, int *out_count)
{
    *out_count = 0;

    buf_t body, cmd, resp;
    buf_reset(&body);
    buf_dbl(&body, target_time_s);
    cmd_prepend_header(&body, CMD_SIMSTEP, &cmd);
    if (send_one_command(t, &cmd) < 0) return -1;
    if (recv_one_response(t, &resp) < 0) return -1;

    int off = parse_status_block(&resp, CMD_SIMSTEP);
    if (off < 0) return -1;

    size_t i = (size_t)off;
    if (i == resp.len) return 0;   /* no active subscriptions */

    /* Eight-byte header before the first notification. The first four bytes are
     * the count of attached notifications — informative, and consistent with the
     * number of active subscriptions; the last four are not needed for parsing,
     * since every block is self-delimiting through its own length field.
     *
     * Established by inspecting the bytes of a real SUMO response: this header
     * is not described in the TraCI protocol pages. */
    if (i + 8 > resp.len) return 0;
    i += 8;

    while (i < resp.len && *out_count < max_out) {
        size_t block_start = i;
        uint8_t b0 = resp.data[i++];
        size_t block_size;
        if (b0 == 0) {
            if (i + 4 > resp.len) break;
            block_size = ((size_t)resp.data[i]   << 24) | ((size_t)resp.data[i+1] << 16)
                       | ((size_t)resp.data[i+2] <<  8) |  (size_t)resp.data[i+3];
            i += 4;
        } else {
            block_size = b0;
        }
        /* Malformed block or truncated message: stop here. Whatever is left is
         * lost for THIS step only, which is self-correcting — the next SIMSTEP
         * starts from a fresh, complete TCP message. Refusing to guess past a
         * bad length keeps a single corrupt response from being reinterpreted as
         * plausible sensor readings. */
        if (block_size < 2 || block_start + block_size > resp.len) break;
        size_t block_end = block_start + block_size;
        if (i >= block_end) { i = block_end; continue; }

        uint8_t resp_cmd_id = resp.data[i++];
        int domain = 0;
        if (resp_cmd_id == (uint8_t)(CMD_SUBSCRIBE_TL_VARIABLE + RESPONSE_OFFSET))
            domain = TRACI_DOMAIN_TL;
        else if (resp_cmd_id == (uint8_t)(CMD_SUBSCRIBE_LANEAREA_VARIABLE + RESPONSE_OFFSET))
            domain = TRACI_DOMAIN_LANEAREA;

        if (domain == 0) { i = block_end; continue; }   /* notification handled elsewhere */

        if (i + 4 > block_end) { i = block_end; continue; }
        uint32_t slen = ((uint32_t)resp.data[i]   << 24) | ((uint32_t)resp.data[i+1] << 16)
                      | ((uint32_t)resp.data[i+2] <<  8) |  (uint32_t)resp.data[i+3];
        i += 4;
        if (i + slen > block_end) { i = block_end; continue; }
        char obj_id[TRACI_MAX_ID_LEN];
        size_t copy = (size_t)slen < sizeof obj_id - 1 ? (size_t)slen : sizeof obj_id - 1;
        memcpy(obj_id, &resp.data[i], copy);
        obj_id[copy] = '\0';
        i += slen;

        if (i >= block_end) { i = block_end; continue; }
        uint8_t var_count = resp.data[i++];

        for (uint8_t v = 0; v < var_count; ++v) {
            if (i + 2 > block_end) break;
            i++;                             /* var_id: one variable per subscription, so unused */
            uint8_t status = resp.data[i++];
            if (status != 0x00) break;       /* no value follows: abandon this block */
            if (i >= block_end) break;
            uint8_t value_type = resp.data[i++];
            /* In subscription notifications, unlike GET responses, SUMO
             * reserves 8 bytes for a TYPE_INTEGER value instead of 4: the first
             * four big-endian bytes are the value, the last four are zero
             * padding. Also established by binary inspection. */
            if (value_type != TYPE_INTEGER || i + 8 > block_end) break;
            int32_t val = ((int32_t)resp.data[i]   << 24) | ((int32_t)resp.data[i+1] << 16)
                        | ((int32_t)resp.data[i+2] <<  8) |  (int32_t)resp.data[i+3];
            i += 8;
            if (*out_count < max_out) {
                out[*out_count].domain = domain;
                snprintf(out[*out_count].object_id, sizeof out[*out_count].object_id, "%s", obj_id);
                out[*out_count].value = (int)val;
                (*out_count)++;
            }
        }
        i = block_end;
    }
    return 0;
}
