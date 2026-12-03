/*
 * traci.h — Client TraCI minimale (TCP) per il controller real-time.
 *
 * TraCI e' il protocollo binario di SUMO. Spec:
 *   https://sumo.dlr.de/docs/TraCI/Protocol.html
 *
 * Formato base di un messaggio:
 *   [int32 total_len][uint8 cmd_len][uint8 cmd_id][payload...]
 * tutto big-endian.
 *
 * Comandi implementati (sufficienti alla demo Test_1):
 *
 *   simulation:
 *     SIMSTEP                          0x02
 *     CLOSE                            0x7F
 *
 *   trafficlight:
 *     GET_TL_VARIABLE                  0xa2
 *       VAR_TL_REDYELLOWGREEN (0x20)   -> string
 *     SET_TL_STATE                     0xc2
 *       VAR_TL_REDYELLOWGREEN (0x20)   <- string
 *
 *   lanearea (E2 detector):
 *     GET_LANEAREA_VARIABLE            0xad
 *       VAR_LANEAREA_JAM_VEH  (0x10)   -> integer
 *
 *   vehicle:
 *     GET_VEHICLE_VARIABLE             0xa4
 *       VAR_ID_LIST           (0x00)   -> stringList
 *       VAR_TYPE              (0x4f)   -> string
 *       VAR_ROAD_ID           (0x50)   -> string
 *       VAR_LANE_ID           (0x51)   -> string
 *       VAR_SPEED             (0x40)   -> double
 *       VAR_LANEPOSITION      (0x56)   -> double
 *
 *   vehicletype:
 *     GET_VEHICLETYPE_VARIABLE         0xa5
 *       VAR_VCLASS            (0x49)   -> string
 *
 *   subscription (dati agganciati alla risposta di SIMSTEP, vedi sotto):
 *     SUBSCRIBE_LANEAREA_VARIABLE      0xdd  -> notifica 0xed
 *     SUBSCRIBE_TL_VARIABLE            0xd2  -> notifica 0xe2
 *
 * Tutte le funzioni ritornano 0 in caso di successo, -1 in caso di errore.
 */

#ifndef GREENLIGHT_TRACI_H
#define GREENLIGHT_TRACI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Manico opaco verso il socket TraCI. */
typedef struct gl_traci gl_traci_t;

/* Optional elapsed-time diagnostics, owned by the single socket thread.
 * Readiness includes poll and its bookkeeping; none of these are CPU WCET. */
typedef struct {
    bool enabled;
    uint64_t wait_ns, send_ns, receive_ns;
    uint64_t bytes_sent, bytes_received;
    uint64_t wait_calls, send_calls, receive_calls;
} traci_io_measure_t;
void traci_begin_io_measurement(gl_traci_t *t);
traci_io_measure_t traci_end_io_measurement(gl_traci_t *t);

/* Limiti delle API "lista" (numero massimo elementi e lunghezza max id). */
#define TRACI_MAX_IDS         128
#define TRACI_MAX_ID_LEN       64

/* ============================================================
 *   Connessione / shutdown / step
 * ============================================================ */

/* Apre la connessione TCP al server SUMO. */
gl_traci_t *traci_connect(const char *host, int port);

/* Come traci_connect, ma ritenta ogni 200 ms fino a timeout_s secondi:
 * elimina la race fra l'avvio di SUMO e quello del controller. */
gl_traci_t *traci_connect_retry(const char *host, int port, double timeout_s);

/* Chiude la connessione (manda anche CLOSE 0x7f). */
void traci_close(gl_traci_t *t);

/* Absolute per-transaction failure budget; a failure closes the transport. */
int traci_set_timeout_ms(gl_traci_t *t, unsigned timeout_ms);
bool traci_connected(const gl_traci_t *t);
/* Optional aggregate cap shared by all transactions of one gateway cycle. */
void traci_set_cycle_deadline(gl_traci_t *t, uint64_t deadline_ns);
int traci_get_tl_program(gl_traci_t *t, const char *id, char *out, size_t size);

/* ============================================================
 *   Traffic light
 * ============================================================ */

/* Legge lo stato RYG del traffic light (es. "GGggrrrrGGGg"). */
int traci_get_tl_state(gl_traci_t *t, const char *tl_id,
                       char *buf, size_t buf_size);

/* Imposta lo stato RYG del traffic light (override del programma corrente). */
int traci_set_tl_state(gl_traci_t *t, const char *tl_id, const char *state);

/* Cambia il programma attivo del traffic light (var 0x23).
 * Il programID deve esistere nella rete (vedi tllogic_static.add.xml). */
int traci_set_tl_program(gl_traci_t *t, const char *tl_id, const char *program_id);

/* Forza l'indice di fase del programma attivo (var 0x22).
 * SUMO continuera' poi a far avanzare le fasi successive secondo il
 * programma corrente. */
int traci_set_tl_phase(gl_traci_t *t, const char *tl_id, int phase_idx);

/* ============================================================
 *   Lane area detector (E2)
 * ============================================================ */

/* Lunghezza reale (m) di una corsia. Serve perche' la lunghezza
 * "drivabile" di una lane e' piu' corta della distanza nodo-nodo:
 * netconvert la accorcia per far spazio alla geometria dell'incrocio.
 * Usare questo valore (non la distanza tra i nodi) per l'ETA. */
int traci_get_lane_length(gl_traci_t *t, const char *lane_id, double *out);

/* ============================================================
 *   Vehicle / VehicleType
 * ============================================================ */

/* Restituisce la lista degli ID di tutti i veicoli attivi.
 * 'ids' deve essere un array di TRACI_MAX_IDS x TRACI_MAX_ID_LEN.
 * In '*count' viene scritto il numero effettivo di ID copiati. */
int traci_get_vehicle_ids(gl_traci_t *t,
                          char ids[][TRACI_MAX_ID_LEN], int *count);

/* Restituisce il vType del veicolo (es. "emergency"). */
int traci_get_vehicle_type(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size);

/* Restituisce l'edge corrente del veicolo (es. "incrocio1_to_incrocio2"). */
int traci_get_vehicle_road(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size);

/* Restituisce la lane corrente del veicolo (es. "incrocio1_to_incrocio2_0"). */
int traci_get_vehicle_lane(gl_traci_t *t, const char *veh_id,
                           char *buf, size_t buf_size);

/* Velocita' istantanea del veicolo (m/s). */
int traci_get_vehicle_speed(gl_traci_t *t, const char *veh_id, double *out);

/* Posizione lungo la corsia corrente (m dall'inizio della corsia). Serve
 * per calcolare l'ETA all'incrocio successivo (emergency v2, M3). */
int traci_get_vehicle_lanepos(gl_traci_t *t, const char *veh_id, double *out);

/* vClass associato a un vType (es. "emergency", "passenger", ...). */
int traci_get_vtype_class(gl_traci_t *t, const char *vtype_id,
                          char *buf, size_t buf_size);

/* ============================================================
 *   Subscription (dati agganciati alla risposta di SIMSTEP)
 *
 *   Motivazione: con una GET per ogni detector/TL il gateway farebbe un
 *   round-trip TCP per ogni variabile letta (~30 per Test_1, uno per
 *   ogni sensing). Con le subscription, SUMO allega il valore corrente
 *   di ogni variabile sottoscritta direttamente alla risposta del
 *   comando SIMSTEP: un solo round-trip per l'intero sensing di uno
 *   step (ARCHITETTURA.md par. 4). Si sottoscrive una volta sola in
 *   init; ogni traci_simulation_step_ex() successiva le restituisce
 *   tutte insieme.
 * ============================================================ */

#define TRACI_DOMAIN_TL         1
#define TRACI_DOMAIN_LANEAREA   2

#define TRACI_MAX_SUB_RESULTS  48

typedef struct {
    int  domain;                        /* TRACI_DOMAIN_* */
    char object_id[TRACI_MAX_ID_LEN];
    int  value;
} traci_sub_int_t;

/* Sottoscrive una variabile intera per (praticamente) tutta la durata
 * della simulazione. Va chiamata una sola volta per oggetto, in init. */
int traci_subscribe_tl_phase(gl_traci_t *t, const char *tl_id);
int traci_subscribe_lanearea_jam(gl_traci_t *t, const char *det_id);

/* Advances the simulation and collects subscription results in 'out' (max_out,
 * *out_count effettivi) i valori di tutte le subscription attive
 * consegnati con questa risposta. Le subscription in errore (status
 * SUMO != OK) vengono scartate silenziosamente: il chiamante le vedra'
 * mancanti in 'out' e potra' trattarle come dato non aggiornato. */
int traci_simulation_step_ex(gl_traci_t *t, double target_time_s,
                             traci_sub_int_t *out, int max_out, int *out_count);

#endif /* GREENLIGHT_TRACI_H */
