/*
 * Name: Iran Sousa
 * Company: Dynaminds Electronics
 * Contact: dynamindelectronics@gmail.com
 * Created: 2026-10-11
 */

#include "storage_task.h"
#include "fatfs.h"
#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"   /* taskENTER_CRITICAL: cauda do log em RAM */
#include "cmsis_os2.h"
#include "system_types.h"
#include "sha256.h"
#include "usb_crc32.h"
#include <stdio.h>
#include <string.h>

/* Fila estatica (DTCM ja' esta' ~85% usada — ver 00-auditoria.md; manter a
 * profundidade modesta). Cada item carrega COPIAS (arrays de char fixos,
 * nao ponteiros) de tudo que precisa para montar a linha depois — o
 * chamador pode usar buffers de pilha, o item fica valido ate' ser
 * processado independente do tempo de vida de quem enfileirou. */
#define STORAGE_QUEUE_DEPTH    (8u)
#define STORAGE_TASK_POLL_MS   (200u)
#define STORAGE_REMOUNT_PERIOD_MS (2000u)
#define STORAGE_SCAN_BLOCK     (1024u)
#define STORAGE_LOG_CHAINS     (3u)

typedef enum {
    STORAGE_MSG_LOG_EVENT = 0,
    STORAGE_MSG_LOG_ERROR,
    STORAGE_MSG_LOG_AUDIT,
    STORAGE_MSG_TEST_REC,
    STORAGE_MSG_FS_JOB      /* Fase 7.5: pedido de leitura do USB (dados em s_fs_job) */
} StorageTask_MsgType_t;

typedef struct {
    StorageTask_MsgType_t type;

    /* --- log (EVENT/ERROR/AUDIT) --- */
    StorageFormat_DateTime_t datetime;
    int8_t   tz_offset_hours;
    uint32_t seq;
    char     code[8];
    uint32_t test_id;       /* 0 = sem ensaio associado */
    char     state_name[16];
    float    pressure_mmhg;
    char     message[64];

    /* --- TEST_REC (reaproveita datetime/test_id acima) --- */
    char     participant_id[8];
    char     operator_id[8];
    uint16_t cycle_number;
    CycleRecord_Metrics_t metrics;
    char     device_id[24];
    char     firmware_version[16];
    StorageFormat_DateTime_t last_calibration;
} StorageTask_QueueMsg_t;

static StaticQueue_t             s_queue_cb;
static StorageTask_QueueMsg_t    s_queue_buf[STORAGE_QUEUE_DEPTH];
static osMessageQueueId_t        s_queue;

/* Fase 7.5: fim de um pedido de leitura do USB (ver process_fs_job). */
static osSemaphoreId_t           s_fs_done;
static StaticSemaphore_t         s_fs_done_cb;

static StorageTask_Stats_t       s_stats;

/* FIL._FS_TINY==0 (ffconf.h) da' a cada arquivo aberto um buffer de setor
 * PROPRIO (fp->buf[512]), usado por f_write() pra' escritas parciais e
 * mandado ao cartao via DMA dentro de f_sync()/f_close() (disk_write(...,
 * fp->buf, ...), ff.c). Se este FIL fosse uma variavel local de pilha de
 * append_line(), fp->buf cairia na pilha da storageTask — DTCMRAM,
 * inalcancavel pela IDMA do SDMMC1 (mesmo motivo de SDFatFS/SDFile em
 * RAM_D1, ver STM32H723xG_flash.ld). Achado em bancada (2026-10):
 * f_write() sempre "funcionava" (so' copia pro buffer, sem DMA) mas
 * f_close()/f_sync() sempre falhava com FR_DISK_ERR (o 1o DMA de verdade
 * deste FIL). static + DMA_BUFFER resolve; storageTask so' abre um arquivo
 * de cada vez (serial, sincrono), entao reaproveitar uma unica instancia
 * entre chamadas e' seguro. */
static FIL s_append_file DMA_BUFFER;
static FIL s_read_file DMA_BUFFER;
static uint8_t s_scan_buf[STORAGE_SCAN_BLOCK] DMA_BUFFER __attribute__((aligned(32)));

/* So' a storageTask usa: linhas de 512 B nao cabem com folga na pilha dela. */
static char s_line[STORAGE_FORMAT_LINE_MAX];
static char s_line_aux[STORAGE_FORMAT_LINE_MAX];

/* Maior ID ja' usado, relido de /tests/index.csv a cada montagem: o ID do
 * ensaio nunca se repete, mesmo apos reset (formato-logs.md, regra 5). */
static uint32_t s_last_test_id;
static uint8_t  s_test_id_ready;

/* Copia da curva do ensaio ate' a storageTask gravar o .csv. */
static int16_t  s_curve[STORAGE_CURVE_MAX] DMA_BUFFER;
static uint16_t s_curve_count;
static volatile uint8_t s_curve_pending;

/* Uma corrente de hash POR ARQUIVO de log do mes (events/errors/audit) —
 * cada arquivo e' encadeado independentemente (Apendice C: "o 1o registro
 * do mes referencia o ultimo hash do mes anterior", por arquivo). A primeira
 * linha apos montar o cartao retoma do ultimo hash gravado no arquivo (ver
 * recover_chain); na virada do mes a corrente simplesmente continua. */
static uint8_t      s_chain_recovered[STORAGE_LOG_CHAINS];
static AuditChain_t s_chain_events;
static AuditChain_t s_chain_errors;
static AuditChain_t s_chain_audit;
static uint8_t      s_chains_initialized;

void StorageTask_InitQueue(void)
{
    osMessageQueueAttr_t attr;

    memset(&s_queue_cb, 0, sizeof(s_queue_cb));
    memset(&s_queue_buf, 0, sizeof(s_queue_buf));
    memset(&s_stats, 0, sizeof(s_stats));
    s_stats.last_write_step = 0xFFu;   /* 0xFF = nenhuma escrita tentada ainda */
    s_stats.last_write_fresult = 0xFFu;

    memset(&attr, 0, sizeof(attr));
    attr.name = "storageQueue";
    attr.cb_mem = &s_queue_cb;
    attr.cb_size = sizeof(s_queue_cb);
    attr.mq_mem = &s_queue_buf[0];
    attr.mq_size = sizeof(s_queue_buf);

    s_queue = osMessageQueueNew(STORAGE_QUEUE_DEPTH, sizeof(StorageTask_QueueMsg_t), &attr);

    {
        osSemaphoreAttr_t sattr;
        memset(&sattr, 0, sizeof(sattr));
        sattr.name = "storageFsDone";
        sattr.cb_mem = &s_fs_done_cb;
        sattr.cb_size = sizeof(s_fs_done_cb);
        s_fs_done = osSemaphoreNew(1u, 0u, &sattr); /* binario, comeca vazio */
    }

    if (s_chains_initialized == 0u) {
        AuditChain_Init(&s_chain_events, NULL);
        AuditChain_Init(&s_chain_errors, NULL);
        AuditChain_Init(&s_chain_audit, NULL);
        s_chains_initialized = 1u;
    }
}

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    if (src == NULL) { dst[0] = '\0'; return; }
    strncpy(dst, src, dst_size - 1u);
    dst[dst_size - 1u] = '\0';
}

static int enqueue(const StorageTask_QueueMsg_t *msg)
{
    if (s_queue == NULL) { return -1; }
    if (osMessageQueuePut(s_queue, msg, 0u, 0u) != osOK) {
        s_stats.messages_dropped++;
        return -1;
    }
    return 0;
}

/* Cauda do log em RAM (ver storage_task.h). s_tail_count = total ja'
 * gravado (corre livre); a posicao da linha k e' k % STORAGE_LOG_TAIL_LEN. */
static StorageTask_LogTailEntry_t s_tail[STORAGE_LOG_TAIL_LEN];
static uint32_t s_tail_count;
static uint32_t s_log_seq;

static int submit_log(StorageTask_MsgType_t type, const StorageFormat_LogEntry_t *entry)
{
    StorageTask_QueueMsg_t msg;
    StorageTask_LogTailEntry_t *slot;

    memset(&msg, 0, sizeof(msg));
    msg.type = type;
    msg.datetime = entry->datetime;
    msg.tz_offset_hours = entry->tz_offset_hours;
    copy_str(msg.code, sizeof(msg.code), entry->code);
    msg.test_id = entry->test_id;
    copy_str(msg.state_name, sizeof(msg.state_name), entry->state_name);
    msg.pressure_mmhg = entry->pressure_mmhg;
    copy_str(msg.message, sizeof(msg.message), entry->message);

    /* Numeracao unica + copia para a cauda: varias tarefas chamam isto
     * (usbProtoTask, appTask, uiTask), entao a secao critica cobre o
     * incremento e a copia (~90 bytes, poucos microssegundos). */
    taskENTER_CRITICAL();
    msg.seq = ++s_log_seq;
    slot = &s_tail[s_tail_count % STORAGE_LOG_TAIL_LEN];
    slot->datetime = msg.datetime;
    slot->seq = msg.seq;
    slot->level = (type == STORAGE_MSG_LOG_ERROR) ? (uint8_t)STORAGE_LOG_LEVEL_ERR
                : (type == STORAGE_MSG_LOG_AUDIT) ? (uint8_t)STORAGE_LOG_LEVEL_AUDIT
                                                  : (uint8_t)STORAGE_LOG_LEVEL_EVT;
    memcpy(slot->code, msg.code, sizeof(slot->code));
    memcpy(slot->message, msg.message, sizeof(slot->message));
    s_tail_count++;
    taskEXIT_CRITICAL();

    return enqueue(&msg);
}

uint8_t StorageTask_GetLogTail(uint32_t newest_offset, StorageTask_LogTailEntry_t *out)
{
    uint8_t found = 0u;

    if (out == NULL) {
        return 0u;
    }
    taskENTER_CRITICAL();
    if ((newest_offset < s_tail_count) && (newest_offset < STORAGE_LOG_TAIL_LEN)) {
        *out = s_tail[(s_tail_count - 1u - newest_offset) % STORAGE_LOG_TAIL_LEN];
        found = 1u;
    }
    taskEXIT_CRITICAL();
    return found;
}

int StorageTask_LogEvent(const StorageFormat_LogEntry_t *entry)
{
    return submit_log(STORAGE_MSG_LOG_EVENT, entry);
}

int StorageTask_LogError(const StorageFormat_LogEntry_t *entry)
{
    return submit_log(STORAGE_MSG_LOG_ERROR, entry);
}

int StorageTask_LogAudit(const StorageFormat_LogEntry_t *entry)
{
    return submit_log(STORAGE_MSG_LOG_AUDIT, entry);
}

int StorageTask_SubmitTestRecord(const StorageFormat_RecInfo_t *info)
{
    StorageTask_QueueMsg_t msg;

    memset(&msg, 0, sizeof(msg));
    msg.type = STORAGE_MSG_TEST_REC;
    msg.test_id = info->test_id;
    msg.datetime = info->datetime;
    copy_str(msg.participant_id, sizeof(msg.participant_id), info->participant_id);
    copy_str(msg.operator_id, sizeof(msg.operator_id), info->operator_id);
    msg.cycle_number = info->cycle_number;
    msg.metrics = info->metrics;
    copy_str(msg.device_id, sizeof(msg.device_id), info->device_id);
    copy_str(msg.firmware_version, sizeof(msg.firmware_version), info->firmware_version);
    msg.last_calibration = info->last_calibration;

    if ((info->curve != NULL) && (info->curve_count > 0u) && (s_curve_pending == 0u)) {
        uint16_t n = (info->curve_count > STORAGE_CURVE_MAX) ? (uint16_t)STORAGE_CURVE_MAX
                                                             : info->curve_count;

        memcpy(s_curve, info->curve, (size_t)n * sizeof(s_curve[0]));
        s_curve_count = n;
        s_curve_pending = 1u;
    }

    if (enqueue(&msg) != 0) {
        s_curve_pending = 0u;
        return -1;
    }
    return 0;
}

StorageTask_Stats_t StorageTask_GetStats(void)
{
    return s_stats;
}

/* Cria cada diretorio do caminho (menos o nome do arquivo em si). FatFS
 * nao cria subdiretorios recursivamente — precisa ir nivel por nivel.
 * f_mkdir() devolvendo FR_EXIST e' esperado e ignorado; qualquer outro erro
 * fica registrado em s_stats (ver storage_task.h) — antes era descartado
 * (void), escondendo uma falha aqui atras de um FR_INT_ERR aparentemente
 * vindo so' do f_open() seguinte. */
static void ensure_dir_path(const char *file_path)
{
    char buf[STORAGE_FORMAT_PATH_MAX];
    size_t len = strlen(file_path);
    size_t i;
    FRESULT fr;

    if (len >= sizeof(buf)) { return; }
    strcpy(buf, file_path);

    for (i = 1u; i < len; i++) {
        if (buf[i] == '/') {
            buf[i] = '\0';
            fr = f_mkdir(buf);
            if ((fr != FR_OK) && (fr != FR_EXIST)) {
                s_stats.last_write_step = 0u;
                s_stats.last_write_fresult = (uint8_t)fr;
            }
            buf[i] = '/';
        }
    }
}

/* Abre em modo "append" (cria se nao existir, posiciona no fim), escreve
 * a linha + '\n', fecha.
 *
 * Achado em bancada (2026-10): f_close() (ff.c) faz f_sync() ANTES de
 * liberar o lock do arquivo (dec_lock so' roda se f_sync()==FR_OK) — se o
 * sync (gravacao da entrada de diretorio/tamanho do arquivo) falhar,
 * f_close() retorna erro E o lock fica preso, travando a PROXIMA abertura
 * do mesmo arquivo com FR_LOCKED. O retorno de f_close() estava sendo
 * descartado aqui ((void)f_close(...)) — uma falha de sync silenciosa
 * contava como sucesso (messages_processed++) mesmo a linha nunca tendo
 * sido persistida de verdade (arquivo aparecia vazio no cartao). Agora o
 * retorno de f_close() e' conferido e tratado como erro real. */
static int append_line(const char *path, const char *line)
{
    FIL *file = &s_append_file;
    FRESULT fr;
    FRESULT fr_close;
    UINT written;
    size_t len = strlen(line);

    ensure_dir_path(path);

    fr = f_open(file, path, FA_WRITE | FA_OPEN_APPEND);
    if (fr != FR_OK) {
        s_stats.last_write_step = 1u;
        s_stats.last_write_fresult = (uint8_t)fr;
        return -1;
    }

    fr = f_write(file, line, (UINT)len, &written);
    if (fr != FR_OK) {
        s_stats.last_write_step = 2u;
        s_stats.last_write_fresult = (uint8_t)fr;
        (void)f_close(file);
        return -1;
    }
    if (written != (UINT)len) {
        s_stats.last_write_step = 4u;
        s_stats.last_write_fresult = 0xFFu;
        (void)f_close(file);
        return -1;
    }
    fr = f_write(file, "\n", 1u, &written);
    if (fr != FR_OK) {
        s_stats.last_write_step = 3u;
        s_stats.last_write_fresult = (uint8_t)fr;
        (void)f_close(file);
        return -1;
    }

    fr_close = f_close(file);
    if (fr_close != FR_OK) {
        s_stats.last_write_step = 5u;
        s_stats.last_write_fresult = (uint8_t)fr_close;
        return -1;
    }

    return 0;
}

/* Devolve 1 se o trecho final de `path` tem um hash completo. */
static uint8_t read_tail_hash(const char *path, char *out_hex)
{
    FSIZE_t size;
    UINT n = 0u;
    uint8_t found = 0u;

    if (f_open(&s_read_file, path, FA_READ) != FR_OK) {
        return 0u;
    }
    size = f_size(&s_read_file);
    if (f_lseek(&s_read_file, StorageFormat_TailReadOffset((uint32_t)size, STORAGE_SCAN_BLOCK)) == FR_OK) {
        if (f_read(&s_read_file, s_scan_buf, STORAGE_SCAN_BLOCK, &n) == FR_OK) {
            found = StorageFormat_FindLastHash((const char *)s_scan_buf, (size_t)n, out_hex);
        }
    }
    (void)f_close(&s_read_file);
    return found;
}

/* Retoma a corrente do arquivo do mes da linha ou, se ele nao existir, do mes
 * anterior. Sem hash valido a corrente recomeca do genesis (cartao novo ou
 * linhas cortadas por firmware antigo). */
static void recover_chain(AuditChain_t *chain, const char *subdir,
                          const StorageFormat_DateTime_t *dt)
{
    char hash_hex[AUDIT_CHAIN_HASH_HEX_LEN + 1u];
    char path[STORAGE_FORMAT_PATH_MAX];
    uint16_t year = dt->year;
    uint8_t month = dt->month;

    StorageFormat_BuildLogPath(subdir, year, month, path, sizeof(path));
    if (read_tail_hash(path, hash_hex) == 0u) {
        if (month > 1u) {
            month--;
        } else {
            month = 12u;
            year--;
        }
        StorageFormat_BuildLogPath(subdir, year, month, path, sizeof(path));
        if (read_tail_hash(path, hash_hex) == 0u) {
            return;
        }
    }
    AuditChain_Init(chain, hash_hex);
}

static int process_log_message(const StorageTask_QueueMsg_t *msg)
{
    StorageFormat_LogEntry_t entry;
    AuditChain_t *chain;
    const char *subdir;
    uint32_t chain_idx;
    char path[STORAGE_FORMAT_PATH_MAX];

    memset(&entry, 0, sizeof(entry));
    entry.datetime = msg->datetime;
    entry.tz_offset_hours = msg->tz_offset_hours;
    entry.seq = msg->seq;
    entry.code = msg->code;
    entry.test_id = msg->test_id;
    entry.state_name = msg->state_name;
    entry.pressure_mmhg = msg->pressure_mmhg;
    entry.message = msg->message;

    switch (msg->type) {
        case STORAGE_MSG_LOG_EVENT: entry.level = STORAGE_LOG_LEVEL_EVT; chain = &s_chain_events; subdir = "events"; chain_idx = 0u; break;
        case STORAGE_MSG_LOG_ERROR: entry.level = STORAGE_LOG_LEVEL_ERR; chain = &s_chain_errors; subdir = "errors"; chain_idx = 1u; break;
        case STORAGE_MSG_LOG_AUDIT: entry.level = STORAGE_LOG_LEVEL_AUDIT; chain = &s_chain_audit; subdir = "audit"; chain_idx = 2u; break;
        default: return -1;
    }

    if (s_chain_recovered[chain_idx] == 0u) {
        recover_chain(chain, subdir, &msg->datetime);
        s_chain_recovered[chain_idx] = 1u;
    }

    StorageFormat_BuildLogLine(&entry, chain, s_line, sizeof(s_line));
    StorageFormat_BuildLogPath(subdir, msg->datetime.year, msg->datetime.month, path, sizeof(path));

    return append_line(path, s_line);
}

static int scan_test_index_file(void);

/* Ensaios apagados pelo app DEV (2026-12): o maior ID usado fica neste
 * arquivo, para a numeracao continuar mesmo sem o index.csv. */
#define STORAGE_TESTS_DIR      "/tests"
#define STORAGE_BASE_ID_PATH   "/tests/base_id.txt"
#define STORAGE_ERASE_MAX_DEPTH (4u)

/* Maior ID gravado em base_id.txt ("T00000123"); 0 se nao existe ou ilegivel. */
static uint32_t read_base_id(void)
{
    uint32_t id = 0u;
    UINT n = 0u;
    UINT i;

    if (f_open(&s_read_file, STORAGE_BASE_ID_PATH, FA_READ) != FR_OK) {
        return 0u;
    }
    if (f_read(&s_read_file, s_scan_buf, 32u, &n) != FR_OK) {
        n = 0u;
    }
    (void)f_close(&s_read_file);
    for (i = 0u; i < n; i++) {
        if ((s_scan_buf[i] >= (uint8_t)'0') && (s_scan_buf[i] <= (uint8_t)'9')) {
            id = (id * 10u) + (uint32_t)(s_scan_buf[i] - (uint8_t)'0');
        } else if (s_scan_buf[i] != (uint8_t)'T') {
            break;
        } else {
            /* prefixo T */
        }
    }
    return id;
}

/* Le o index.csv inteiro; devolve 0 se o maior ID ficou conhecido (arquivo
 * ausente = cartao novo, comeca do 1, ou do base_id.txt). */
static int scan_test_index(void)
{
    int rc = scan_test_index_file();
    uint32_t base;

    if (rc == 0) {
        base = read_base_id();
        if (base > s_last_test_id) {
            s_last_test_id = base;
        }
    }
    return rc;
}

static int scan_test_index_file(void)
{
    StorageFormat_IndexScan_t scan;
    char path[STORAGE_FORMAT_PATH_MAX];
    FRESULT fr;
    UINT n;

    memset(&scan, 0, sizeof(scan));
    StorageFormat_BuildIndexPath(path, sizeof(path));
    fr = f_open(&s_read_file, path, FA_READ);
    if ((fr == FR_NO_FILE) || (fr == FR_NO_PATH)) {
        s_last_test_id = 0u;
        s_test_id_ready = 1u;
        return 0;
    }
    if (fr != FR_OK) {
        return -1;
    }
    do {
        fr = f_read(&s_read_file, s_scan_buf, STORAGE_SCAN_BLOCK, &n);
        if (fr == FR_OK) {
            StorageFormat_IndexScanFeed(&scan, s_scan_buf, (size_t)n);
        }
    } while ((fr == FR_OK) && (n == STORAGE_SCAN_BLOCK));
    (void)f_close(&s_read_file);
    if (fr != FR_OK) {
        return -1;
    }
    s_last_test_id = scan.max_id;
    s_test_id_ready = 1u;
    return 0;
}

/* Grava a curva do ensaio (.csv) e devolve o SHA-256 do que foi escrito. */
static int write_curve(const char *path, char *sha_hex, size_t sha_hex_size)
{
    FIL *file = &s_append_file;
    Sha256_Ctx_t sha;
    uint8_t digest[SHA256_DIGEST_SIZE];
    uint32_t i;
    UINT written;
    size_t len;
    FRESULT fr;

    ensure_dir_path(path);
    fr = f_open(file, path, FA_WRITE | FA_CREATE_ALWAYS);
    if (fr != FR_OK) {
        s_stats.last_write_step = 1u;
        s_stats.last_write_fresult = (uint8_t)fr;
        return -1;
    }
    Sha256_Init(&sha);
    len = (size_t)snprintf(s_line_aux, sizeof(s_line_aux), "%s\n", STORAGE_FORMAT_CURVE_HEADER);
    for (i = 0u; (i <= (uint32_t)s_curve_count) && (fr == FR_OK); i++) {
        if (i > 0u) {
            StorageFormat_BuildCurveLine(i - 1u, s_curve[i - 1u], s_line_aux, sizeof(s_line_aux));
            len = strlen(s_line_aux);
            s_line_aux[len] = '\n';
            len++;
        }
        Sha256_Update(&sha, (const uint8_t *)s_line_aux, len);
        fr = f_write(file, s_line_aux, (UINT)len, &written);
        if ((fr == FR_OK) && (written != (UINT)len)) {
            fr = FR_DENIED;
        }
    }
    if (fr != FR_OK) {
        s_stats.last_write_step = 2u;
        s_stats.last_write_fresult = (uint8_t)fr;
        (void)f_close(file);
        return -1;
    }
    fr = f_close(file);
    if (fr != FR_OK) {
        s_stats.last_write_step = 5u;
        s_stats.last_write_fresult = (uint8_t)fr;
        return -1;
    }
    Sha256_Final(&sha, digest);
    Sha256_ToHex(digest, sha_hex, sha_hex_size);
    return 0;
}

/* Registra na corrente de eventos os hashes do .rec e do .csv: e' o que torna
 * a alteracao de um ensaio detectavel pela verificacao da corrente. */
static void log_test_hashes(uint32_t test_id, const StorageFormat_DateTime_t *dt,
                            const char *rec_sha_hex, const char *csv_sha_hex)
{
    StorageFormat_LogEntry_t entry;
    char text[64];

    (void)snprintf(text, sizeof(text), "rec=%.24s csv=%.24s", rec_sha_hex, csv_sha_hex);
    memset(&entry, 0, sizeof(entry));
    entry.datetime = *dt;
    entry.tz_offset_hours = STORAGE_TZ_OFFSET_HOURS;
    entry.level = STORAGE_LOG_LEVEL_EVT;
    entry.code = "REC";
    entry.test_id = test_id;
    entry.state_name = "STANDBY";
    entry.message = text;
    (void)submit_log(STORAGE_MSG_LOG_EVENT, &entry);
}

static int process_test_rec_message(const StorageTask_QueueMsg_t *msg)
{
    StorageFormat_RecInfo_t info;
    CycleRecord_NcCode_t nc;
    AuditChain_t index_chain; /* index.csv tambem e' append-only, mas sem
                               * encadeamento de hash no proprio Apendice C
                               * (so' os logs de /logs/ sao encadeados) —
                               * usado aqui apenas como string vazia. */
    Sha256_Ctx_t sha;
    uint8_t digest[SHA256_DIGEST_SIZE];
    char rec_sha_hex[AUDIT_CHAIN_HASH_HEX_LEN + 1u];
    char csv_sha_hex[AUDIT_CHAIN_HASH_HEX_LEN + 1u] = "-";
    char rec_path[STORAGE_FORMAT_PATH_MAX];
    char index_path[STORAGE_FORMAT_PATH_MAX];
    char csv_path[STORAGE_FORMAT_PATH_MAX];
    int rc;

    if ((s_test_id_ready == 0u) && (scan_test_index() != 0)) {
        return -1;
    }

    memset(&info, 0, sizeof(info));
    info.test_id = s_last_test_id + 1u;
    info.participant_id = msg->participant_id;
    info.operator_id = msg->operator_id;
    info.cycle_number = msg->cycle_number;
    info.datetime = msg->datetime;
    info.metrics = msg->metrics;
    info.device_id = msg->device_id;
    info.firmware_version = msg->firmware_version;
    info.last_calibration = msg->last_calibration;

    nc = StorageFormat_BuildRecLine(&info, s_line, sizeof(s_line));
    StorageFormat_BuildTestRecPath(info.test_id, msg->datetime.year, msg->datetime.month,
                                   rec_path, sizeof(rec_path));
    Sha256_Init(&sha);
    Sha256_Update(&sha, (const uint8_t *)s_line, strlen(s_line));
    Sha256_Final(&sha, digest);
    Sha256_ToHex(digest, rec_sha_hex, sizeof(rec_sha_hex));
    rc = append_line(rec_path, s_line);
    if (rc != 0) { return rc; }

    /* index.csv: hash so' por integridade do PROPRIO arquivo index (nao
     * documentado no Apendice C como encadeado entre linhas — usa um hash
     * de uso unico sobre esta linha, sem corrente). */
    AuditChain_Init(&index_chain, NULL);
    {
        char hash_hex[AUDIT_CHAIN_HASH_HEX_LEN + 1u];

        StorageFormat_BuildIndexLine(&info, nc, "", s_line_aux, sizeof(s_line_aux));
        AuditChain_AppendLine(&index_chain, s_line_aux, hash_hex, sizeof(hash_hex));
        StorageFormat_BuildIndexLine(&info, nc, hash_hex, s_line, sizeof(s_line));
    }
    StorageFormat_BuildIndexPath(index_path, sizeof(index_path));
    rc = append_line(index_path, s_line);
    if (rc != 0) { return rc; }
    s_last_test_id = info.test_id;

    if (s_curve_pending != 0u) {
        StorageFormat_BuildTestCsvPath(info.test_id, msg->datetime.year, msg->datetime.month,
                                       csv_path, sizeof(csv_path));
        rc = write_curve(csv_path, csv_sha_hex, sizeof(csv_sha_hex));
        s_curve_pending = 0u;
        if (rc != 0) { return rc; }
    }

    log_test_hashes(info.test_id, &msg->datetime, rec_sha_hex, csv_sha_hex);
    return 0;
}

static int process_message(const StorageTask_QueueMsg_t *msg)
{
    if (msg->type == STORAGE_MSG_TEST_REC) {
        return process_test_rec_message(msg);
    }
    return process_log_message(msg);
}

/* ---- Fase 7.5: leitura do cartao para o USB ------------------------------
 *
 * Um pedido por vez, em s_fs_job (unico cliente: usbProtoTask). Protocolo
 * entre as duas tarefas:
 *   cliente:  s_fs_in_flight==0? -> esvazia o semaforo (sinal velho de um
 *             pedido que estourou o tempo) -> preenche s_fs_job -> in_flight=1
 *             -> poe STORAGE_MSG_FS_JOB na fila -> espera s_fs_done.
 *   storage:  executa, preenche o resultado em s_fs_job, in_flight=0, libera
 *             s_fs_done.
 * Se o cliente desistir (timeout), ele NAO mexe em s_fs_job ate' in_flight
 * voltar a 0 - a storageTask termina o pedido antigo sem atropelar o novo.
 */
typedef enum {
    FS_JOB_LIST = 0,
    FS_JOB_STAT,
    FS_JOB_READ,
    FS_JOB_HASH,
    FS_JOB_ERASE_TESTS
} FsJobOp_t;

typedef struct {
    FsJobOp_t op;
    char      path[100];   /* "0:" + caminho absoluto (<= 96) */
    uint32_t  offset;      /* READ */
    uint16_t  len;         /* READ */
    uint16_t  start;       /* LIST */
    uint8_t   max;         /* LIST */

    StorageFs_Result_t result;
    uint16_t  n_read;      /* READ */
    uint8_t   n;           /* LIST */
    uint8_t   more;        /* LIST */
    StorageFs_Entry_t entries[STORAGE_FS_LIST_MAX]; /* LIST (STAT usa entries[0]) */
    uint32_t  size;        /* HASH */
    uint32_t  crc32;       /* HASH */
    uint8_t   sha256[32];  /* HASH */
} FsJob_t;

static FsJob_t s_fs_job;
static volatile uint8_t s_fs_in_flight;

/* Leitura: FIL proprio (fp->buf vai por DMA - mesmo motivo do
 * s_append_file) e buffer de dados em RAM_D1. f_read de setores inteiros
 * manda o DMA direto no buffer do chamador (sd_diskio.c sem
 * ENABLE_SCRATCH_BUFFER), por isso nao se le direto no destino do cliente
 * (pilha/DTCM): le aqui e copia. Alinhado a 32 B (linha de cache). */
static uint8_t s_fs_data[STORAGE_FS_READ_MAX + 4u] DMA_BUFFER __attribute__((aligned(32)));

/* FILINFO com nome longo (_USE_LFN=2) tem ~270 B: estatico, fora da pilha. */
static FILINFO s_fs_info;
static DIR s_fs_dir;

static StorageFs_Result_t fr_to_result(FRESULT fr)
{
    switch (fr) {
        case FR_OK:            return STORAGE_FS_OK;
        case FR_NO_FILE:
        case FR_NO_PATH:
        case FR_INVALID_NAME:  return STORAGE_FS_NOT_FOUND;
        case FR_NOT_READY:
        case FR_NOT_ENABLED:
        case FR_NO_FILESYSTEM: return STORAGE_FS_NO_SD;
        default:               return STORAGE_FS_IO_ERROR;
    }
}

static void fill_entry(StorageFs_Entry_t *e, const FILINFO *fi)
{
    e->is_dir = ((fi->fattrib & AM_DIR) != 0u) ? 1u : 0u;
    e->size = (uint32_t)fi->fsize;
    e->fdate = fi->fdate;
    e->ftime = fi->ftime;
    copy_str(e->name, sizeof(e->name), fi->fname);
}

static void fs_job_list(FsJob_t *j)
{
    FRESULT fr = f_opendir(&s_fs_dir, j->path);
    uint32_t index = 0u;

    j->n = 0u;
    j->more = 0u;
    if (fr != FR_OK) {
        j->result = fr_to_result(fr);
        return;
    }
    for (;;) {
        fr = f_readdir(&s_fs_dir, &s_fs_info);
        if ((fr != FR_OK) || (s_fs_info.fname[0] == '\0')) {
            break; /* erro ou fim do diretorio */
        }
        if (strlen(s_fs_info.fname) > STORAGE_FS_NAME_MAX) {
            continue; /* o firmware nunca cria nomes assim; nao cabe no protocolo */
        }
        if (index >= j->start) {
            if (j->n >= j->max) {
                j->more = 1u;
                break;
            }
            fill_entry(&j->entries[j->n], &s_fs_info);
            j->n++;
        }
        index++;
    }
    (void)f_closedir(&s_fs_dir);
    j->result = fr_to_result(fr);
}

static void fs_job_stat(FsJob_t *j)
{
    FRESULT fr;

    /* f_stat nao aceita a raiz: trata a parte. */
    if (strcmp(j->path, "0:/") == 0) {
        memset(&j->entries[0], 0, sizeof(j->entries[0]));
        j->entries[0].is_dir = 1u;
        j->result = STORAGE_FS_OK;
        return;
    }
    fr = f_stat(j->path, &s_fs_info);
    if (fr == FR_OK) {
        fill_entry(&j->entries[0], &s_fs_info);
    }
    j->result = fr_to_result(fr);
}

static void fs_job_read(FsJob_t *j)
{
    FRESULT fr = f_open(&s_read_file, j->path, FA_READ);
    UINT br = 0u;
    UINT skip;

    j->n_read = 0u;
    if (fr != FR_OK) {
        j->result = fr_to_result(fr);
        return;
    }
    if (j->offset < (uint32_t)f_size(&s_read_file)) {
        /* f_read() manda setores inteiros direto para o destino, e a IDMA do
         * SDMMC so' escreve em endereco multiplo de 4: partir de offset impar
         * devolvia bytes trocados, sem erro nenhum (achado 2026-10-31). Por
         * isso le de um offset alinhado e descarta a sobra do inicio. */
        skip = j->offset & 3u;
        fr = f_lseek(&s_read_file, j->offset - skip);
        if (fr == FR_OK) {
            fr = f_read(&s_read_file, s_fs_data, (UINT)j->len + skip, &br);
        }
        if ((fr == FR_OK) && (br > skip)) {
            memmove(s_fs_data, &s_fs_data[skip], br - skip);
            br -= skip;
        } else {
            br = 0u;
        }
    } /* offset >= tamanho: fim do arquivo, n_read = 0 */
    (void)f_close(&s_read_file); /* so' leitura: nada para sincronizar */
    j->n_read = (uint16_t)br;
    j->result = fr_to_result(fr);
}

static void fs_job_hash(FsJob_t *j)
{
    static Sha256_Ctx_t sha;
    FRESULT fr = f_open(&s_read_file, j->path, FA_READ);
    uint32_t crc = UsbCrc32_Init();
    UINT br;

    if (fr != FR_OK) {
        j->result = fr_to_result(fr);
        return;
    }
    Sha256_Init(&sha);
    j->size = (uint32_t)f_size(&s_read_file);
    for (;;) {
        br = 0u;
        fr = f_read(&s_read_file, s_fs_data, 512u, &br);
        if ((fr != FR_OK) || (br == 0u)) {
            break;
        }
        Sha256_Update(&sha, s_fs_data, (size_t)br);
        crc = UsbCrc32_Update(crc, s_fs_data, (size_t)br);
    }
    (void)f_close(&s_read_file);
    Sha256_Final(&sha, j->sha256);
    j->crc32 = crc;
    j->result = fr_to_result(fr);
}

/* Apaga o conteudo de `path` (diretorio), recursivo, como o delete_node do
 * manual do FatFs. `path` e' um buffer de STORAGE_FORMAT_PATH_MAX que cresce e
 * volta a cada nivel. Conta os arquivos apagados. */
static FRESULT erase_tree(char *path, uint32_t depth, uint32_t *files)
{
    DIR dir;
    FRESULT fr;
    size_t len = strlen(path);

    if (depth > STORAGE_ERASE_MAX_DEPTH) {
        return FR_DENIED; /* o firmware nunca cria arvore mais funda */
    }
    fr = f_opendir(&dir, path);
    while (fr == FR_OK) {
        fr = f_readdir(&dir, &s_fs_info);
        if ((fr != FR_OK) || (s_fs_info.fname[0] == '\0')) {
            break;
        }
        if ((len + 1u + strlen(s_fs_info.fname)) >= STORAGE_FORMAT_PATH_MAX) {
            fr = FR_INVALID_NAME;
            break;
        }
        path[len] = '/';
        copy_str(&path[len + 1u], STORAGE_FORMAT_PATH_MAX - len - 1u, s_fs_info.fname);
        if ((s_fs_info.fattrib & AM_DIR) != 0u) {
            fr = erase_tree(path, depth + 1u, files);
        } else {
            (*files)++;
        }
        if (fr == FR_OK) {
            fr = f_unlink(path);
        }
        path[len] = '\0';
    }
    (void)f_closedir(&dir);
    return fr;
}

/* Apaga /tests inteiro e grava base_id.txt com o maior ID usado. */
static void fs_job_erase_tests(FsJob_t *j)
{
    static char path[STORAGE_FORMAT_PATH_MAX];
    uint32_t files = 0u;
    FRESULT fr = FR_OK;
    UINT written;
    int len;

    if ((s_test_id_ready == 0u) && (scan_test_index() != 0)) {
        j->result = STORAGE_FS_IO_ERROR; /* sem saber o ultimo ID nao apaga nada */
        return;
    }
    copy_str(path, sizeof(path), STORAGE_TESTS_DIR);
    if (f_stat(path, &s_fs_info) == FR_OK) {
        fr = erase_tree(path, 1u, &files);
    }
    if (fr == FR_OK) {
        fr = f_mkdir(STORAGE_TESTS_DIR);
        if (fr == FR_EXIST) {
            fr = FR_OK;
        }
    }
    if (fr == FR_OK) {
        fr = f_open(&s_append_file, STORAGE_BASE_ID_PATH, FA_WRITE | FA_CREATE_ALWAYS);
    }
    if (fr == FR_OK) {
        len = snprintf(s_line_aux, sizeof(s_line_aux), "T%08lu\n", (unsigned long)s_last_test_id);
        fr = f_write(&s_append_file, s_line_aux, (UINT)len, &written);
        if (f_close(&s_append_file) != FR_OK) {
            fr = FR_DISK_ERR;
        }
    }
    j->size = files;
    j->crc32 = s_last_test_id; /* reaproveita o campo: ultimo ID mantido */
    j->result = fr_to_result(fr);
}

static void process_fs_job(void)
{
    FsJob_t *j = &s_fs_job;

    if (s_stats.sd_mounted == 0u) {
        j->result = STORAGE_FS_NO_SD;
    } else {
        switch (j->op) {
            case FS_JOB_LIST: fs_job_list(j); break;
            case FS_JOB_STAT: fs_job_stat(j); break;
            case FS_JOB_READ: fs_job_read(j); break;
            case FS_JOB_HASH: fs_job_hash(j); break;
            case FS_JOB_ERASE_TESTS: fs_job_erase_tests(j); break;
            default:          j->result = STORAGE_FS_IO_ERROR; break;
        }
    }
    s_fs_in_flight = 0u;
    (void)osSemaphoreRelease(s_fs_done);
}

/* Lado do cliente: prepara, posta e espera. Devolve OK se a storageTask
 * respondeu (o resultado em si fica em s_fs_job.result). */
static StorageFs_Result_t fs_submit(FsJobOp_t op, const char *path, uint32_t timeout_ms)
{
    StorageTask_QueueMsg_t msg;

    if ((s_queue == NULL) || (s_fs_done == NULL) || (path == NULL) || (strlen(path) > 96u)) {
        return STORAGE_FS_BUSY;
    }
    if (s_fs_in_flight != 0u) {
        return STORAGE_FS_BUSY; /* o pedido anterior (que estourou o tempo) ainda esta' rodando */
    }
    (void)osSemaphoreAcquire(s_fs_done, 0u); /* descarta sinal velho */

    s_fs_job.op = op;
    s_fs_job.path[0] = '0'; /* unidade logica do FatFS (SDPath = "0:/") */
    s_fs_job.path[1] = ':';
    copy_str(&s_fs_job.path[2], sizeof(s_fs_job.path) - 2u, path);
    s_fs_in_flight = 1u;

    memset(&msg, 0, sizeof(msg));
    msg.type = STORAGE_MSG_FS_JOB;
    if (osMessageQueuePut(s_queue, &msg, 0u, 0u) != osOK) {
        s_fs_in_flight = 0u;
        return STORAGE_FS_BUSY; /* fila cheia de gravacoes */
    }
    if (osSemaphoreAcquire(s_fs_done, timeout_ms) != osOK) {
        return STORAGE_FS_BUSY; /* in_flight continua 1 ate' a storageTask terminar */
    }
    return STORAGE_FS_OK;
}

StorageFs_Result_t StorageTask_FsList(const char *path, uint16_t start, StorageFs_Entry_t *out,
                                      uint8_t max, uint8_t *n, uint8_t *more, uint32_t timeout_ms)
{
    StorageFs_Result_t r;

    if ((out == NULL) || (n == NULL) || (more == NULL)) {
        return STORAGE_FS_IO_ERROR;
    }
    if (s_fs_in_flight == 0u) {
        s_fs_job.start = start;
        s_fs_job.max = (max > STORAGE_FS_LIST_MAX) ? (uint8_t)STORAGE_FS_LIST_MAX : max;
    }
    r = fs_submit(FS_JOB_LIST, path, timeout_ms);
    if (r != STORAGE_FS_OK) {
        return r;
    }
    if (s_fs_job.result == STORAGE_FS_OK) {
        memcpy(out, s_fs_job.entries, (size_t)s_fs_job.n * sizeof(StorageFs_Entry_t));
        *n = s_fs_job.n;
        *more = s_fs_job.more;
    }
    return s_fs_job.result;
}

StorageFs_Result_t StorageTask_FsStat(const char *path, StorageFs_Entry_t *out, uint32_t timeout_ms)
{
    StorageFs_Result_t r;

    if (out == NULL) {
        return STORAGE_FS_IO_ERROR;
    }
    r = fs_submit(FS_JOB_STAT, path, timeout_ms);
    if (r != STORAGE_FS_OK) {
        return r;
    }
    if (s_fs_job.result == STORAGE_FS_OK) {
        *out = s_fs_job.entries[0];
    }
    return s_fs_job.result;
}

StorageFs_Result_t StorageTask_FsRead(const char *path, uint32_t offset, uint8_t *dst, uint16_t len,
                                      uint16_t *n_read, uint32_t timeout_ms)
{
    StorageFs_Result_t r;

    if ((dst == NULL) || (n_read == NULL) || (len == 0u) || (len > STORAGE_FS_READ_MAX)) {
        return STORAGE_FS_IO_ERROR;
    }
    if (s_fs_in_flight == 0u) {
        s_fs_job.offset = offset;
        s_fs_job.len = len;
    }
    r = fs_submit(FS_JOB_READ, path, timeout_ms);
    if (r != STORAGE_FS_OK) {
        return r;
    }
    if (s_fs_job.result == STORAGE_FS_OK) {
        memcpy(dst, s_fs_data, s_fs_job.n_read);
        *n_read = s_fs_job.n_read;
    }
    return s_fs_job.result;
}

StorageFs_Result_t StorageTask_FsHash(const char *path, uint32_t *size, uint32_t *crc32,
                                      uint8_t sha256[32], uint32_t timeout_ms)
{
    StorageFs_Result_t r;

    if ((size == NULL) || (crc32 == NULL) || (sha256 == NULL)) {
        return STORAGE_FS_IO_ERROR;
    }
    r = fs_submit(FS_JOB_HASH, path, timeout_ms);
    if (r != STORAGE_FS_OK) {
        return r;
    }
    if (s_fs_job.result == STORAGE_FS_OK) {
        *size = s_fs_job.size;
        *crc32 = s_fs_job.crc32;
        memcpy(sha256, s_fs_job.sha256, 32u);
    }
    return s_fs_job.result;
}

StorageFs_Result_t StorageTask_EraseTests(uint32_t *files, uint32_t *last_id, uint32_t timeout_ms)
{
    StorageFs_Result_t r;

    if ((files == NULL) || (last_id == NULL)) {
        return STORAGE_FS_IO_ERROR;
    }
    r = fs_submit(FS_JOB_ERASE_TESTS, STORAGE_TESTS_DIR, timeout_ms);
    if (r != STORAGE_FS_OK) {
        return r;
    }
    if (s_fs_job.result == STORAGE_FS_OK) {
        *files = s_fs_job.size;
        *last_id = s_fs_job.crc32;
    }
    return s_fs_job.result;
}

void StorageTask_Run(void)
{
    uint32_t remount_wait_ms = 0u;
    StorageTask_QueueMsg_t msg;

    for (;;) {
        /* osThreadGetStackSpace() reporta a MINIMA folga ja' observada (high
         * water mark), nao a atual — monotonicamente decrescente, serve
         * como diagnostico permanente (ver storage_task.h). */
        s_stats.storage_task_stack_free_bytes = osThreadGetStackSpace(osThreadGetId());

        if (s_stats.sd_mounted == 0u) {
            if (remount_wait_ms == 0u) {
                FRESULT fr;

                /* Diagnostico (ver nota em storage_task.h): le a deteccao
                 * fisica direto, fora do f_mount, para separar "nao
                 * detectou o cartao" de "detectou mas nao montou". */
                s_stats.card_detected = (BSP_SD_IsDetected() == SD_PRESENT) ? 1u : 0u;

                /* opt=1: forca montagem/deteccao agora, nao espera o 1o
                 * f_open() (quero saber do cartao ausente/corrompido logo,
                 * nao so' quando alguem tentar gravar). */
                fr = f_mount(&SDFatFS, SDPath, 1);
                s_stats.last_mount_fresult = (uint8_t)fr;
                if (fr == FR_OK) {
                    s_stats.sd_mounted = 1u;
                    memset(s_chain_recovered, 0, sizeof(s_chain_recovered));
                    s_test_id_ready = 0u;
                    (void)scan_test_index(); /* falhando, tenta de novo no 1o ensaio */
                } else {
                    s_stats.remount_attempts++;
                }
            }
            remount_wait_ms += STORAGE_TASK_POLL_MS;
            if (remount_wait_ms >= STORAGE_REMOUNT_PERIOD_MS) {
                remount_wait_ms = 0u;
            }
        }

        if (osMessageQueueGet(s_queue, &msg, NULL, STORAGE_TASK_POLL_MS) == osOK) {
            if (msg.type == STORAGE_MSG_FS_JOB) {
                /* Leitura do USB: responde sempre (NO_SD se sem cartao) e
                 * NUNCA desmonta por falha - so' gravacao falha derruba o
                 * cartao. */
                process_fs_job();
            } else if (s_stats.sd_mounted == 0u) {
                s_stats.messages_discarded_no_sd++;
            } else if (process_message(&msg) != 0) {
                s_stats.write_errors++;
                /* Escrita falhou — provavel cartao removido no meio da
                 * operacao. Desmonta explicitamente (nunca trava tentando
                 * escrever num handle morto) e deixa o remount periodico
                 * acima detectar quando (se) o cartao voltar — E005. */
                (void)f_mount(NULL, SDPath, 0);
                s_stats.sd_mounted = 0u;
            } else {
                s_stats.messages_processed++;
            }
        }
    }
}

/*
 * Pendente (fora do escopo desta primeira versao, nunca testada em
 * hardware):
 *  - f_sync a cada N linhas/segundos em vez de so' no f_close (reduz risco
 *    de perda do ULTIMO registro num corte de energia, ao custo de mais
 *    desgaste do cartao).
 *
 * Conferido (nao e' pendencia): _FS_REENTRANT=1 (ffconf.h) ja' tem os
 * callbacks de sincronizacao implementados em
 * Middlewares/Third_Party/FatFs/src/option/syscall.c (mutex/semaforo
 * CMSIS-RTOS2 criado dentro do proprio f_mount()) — util quando USB+
 * storage dividirem o mesmo volume (Fase 7), nao usado ainda porque so'
 * esta tarefa toca FatFS.
 */
