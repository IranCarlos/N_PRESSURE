/*
 * Name: Iran Sousa
 * Company: Dynaminds Electronics
 * Contact: dynamindelectronics@gmail.com
 * Created: 2026-10-11
 *
 * Tarefa de armazenamento (Apendice C/Parte C do prompt do projeto):
 * recebe registros por fila e grava no SD — unico modulo que toca FatFS.
 * Nada de acesso ao SD no contexto do loop de controle: as funcoes
 * StorageTask_Log*()/SubmitTestRecord() so' enfileiram (copiam os dados e
 * devolvem na hora; quem efetivamente abre/escreve arquivo e' a tarefa,
 * de forma assincrona) — ainda assim NAO devem ser chamadas de dentro de
 * ControlLoop_Update()/controlTask (prioridade mais alta do sistema); use
 * appTask/safetyTask/uma fila intermediaria.
 *
 * NUNCA testado em hardware — primeira vez que este projeto escreve no
 * cartao SD. Ver checklist de bancada em 00-auditoria.md antes de habilitar
 * BRINGUP_ENABLE_STORAGE.
 */
#ifndef STORAGE_TASK_H
#define STORAGE_TASK_H

#include <stdint.h>
#include "storage_format.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Chamar uma vez no boot, antes de StartStorageTask()/StorageTask_Run()
 * come,ar a rodar (cria a fila estatica). */
void StorageTask_InitQueue(void);

/* Enfileira um registro (copia os campos — seguro usar buffers locais do
 * chamador). Retorna 0 se enfileirou, -1 se a fila estava cheia (perdido;
 * contabilizado em StorageTask_GetStats().messages_dropped). Nao bloqueia
 * (timeout 0). */
int StorageTask_LogEvent(const StorageFormat_LogEntry_t *entry);
int StorageTask_LogError(const StorageFormat_LogEntry_t *entry);
int StorageTask_LogAudit(const StorageFormat_LogEntry_t *entry);
/* `info->test_id` e' ignorado: a storageTask atribui o proximo ID livre. A
 * curva e' copiada aqui mesmo; `info->curve` nao precisa sobreviver a' chamada. */
int StorageTask_SubmitTestRecord(const StorageFormat_RecInfo_t *info);

/* Fase 7.4: o campo `seq` de StorageFormat_LogEntry_t passado acima e'
 * IGNORADO - a numeracao e' unica, atribuida aqui na submissao (antes cada
 * produtor tinha um contador proprio e os numeros se repetiam entre
 * eventos/erros/auditoria). Reinicia no boot (numeracao persistente fica
 * para quando o contador de ensaios em flash existir).
 *
 * Cauda do log em RAM: as ultimas STORAGE_LOG_TAIL_LEN linhas submetidas
 * (de qualquer nivel), guardadas NA SUBMISSAO - funciona mesmo sem cartao
 * SD e mesmo se a fila encheu. Usada por GET_LOG_TAIL (USB). */
#define STORAGE_LOG_TAIL_LEN (24u)
#define STORAGE_CURVE_MAX    (2400u) /* 240 s a 10 Hz: limite de inflar + plato + desinflar */
#define STORAGE_TZ_OFFSET_HOURS (-3)

typedef struct {
    StorageFormat_DateTime_t datetime;
    uint32_t seq;
    uint8_t  level;      /* StorageFormat_LogLevel_t */
    char     code[8];
    char     message[64];
} StorageTask_LogTailEntry_t;

/* newest_offset = 0 e' a mais recente. Devolve 1 e copia em *out se existe.
 * Pode ser chamada de qualquer tarefa (secao critica curta por dentro). */
uint8_t StorageTask_GetLogTail(uint32_t newest_offset, StorageTask_LogTailEntry_t *out);

/* ---- Fase 7.5: leitura do cartao para o USB (FS_*) ----------------------
 * A storageTask continua sendo a UNICA tarefa que toca o FatFS: estas
 * funcoes postam um pedido na mesma fila das gravacoes e BLOQUEIAM quem
 * chama (a usbProtoTask) ate' a storageTask responder ou `timeout_ms`
 * estourar. Um pedido por vez (so' existe um cliente): enquanto um pedido
 * que estourou o tempo ainda estiver em andamento, o proximo volta BUSY.
 *
 * Nenhum arquivo fica aberto entre pedidos: com _FS_LOCK um arquivo aberto
 * para leitura impediria a proxima linha de log de abrir o MESMO arquivo
 * para escrita (FR_LOCKED -> o cartao seria desmontado como falha). Cada
 * FS_READ abre, posiciona (f_lseek), le e fecha.
 *
 * `path` e' absoluto ("/tests/2026/10/T00000123.rec"), ja' validado pelo
 * chamador (usb_proto_fs.h). Nada aqui grava no cartao. */
typedef enum {
    STORAGE_FS_OK = 0,
    STORAGE_FS_NO_SD,
    STORAGE_FS_NOT_FOUND,
    STORAGE_FS_BUSY,
    STORAGE_FS_IO_ERROR
} StorageFs_Result_t;

#define STORAGE_FS_NAME_MAX  (64u)  /* nomes maiores nao sao listados */
#define STORAGE_FS_LIST_MAX  (12u)
#define STORAGE_FS_READ_MAX  (1024u)

typedef struct {
    uint8_t  is_dir;
    uint32_t size;
    uint16_t fdate;  /* formato FAT cru */
    uint16_t ftime;
    char     name[STORAGE_FS_NAME_MAX + 1u];
} StorageFs_Entry_t;

/* Lista a partir da entrada `start` (paginacao), ate' `max` (<= LIST_MAX).
 * *more = 1 se o diretorio tem mais entradas depois das devolvidas. */
StorageFs_Result_t StorageTask_FsList(const char *path, uint16_t start, StorageFs_Entry_t *out,
                                      uint8_t max, uint8_t *n, uint8_t *more, uint32_t timeout_ms);
StorageFs_Result_t StorageTask_FsStat(const char *path, StorageFs_Entry_t *out, uint32_t timeout_ms);
/* Le ate' `len` (<= READ_MAX) bytes a partir de `offset`; *n_read < len = fim. */
StorageFs_Result_t StorageTask_FsRead(const char *path, uint32_t offset, uint8_t *dst, uint16_t len,
                                      uint16_t *n_read, uint32_t timeout_ms);
/* Tamanho, CRC32 (mesmo do frame USB) e SHA-256 do arquivo inteiro. Le em
 * blocos de 512 B - num arquivo grande ocupa a storageTask; os logs que
 * chegarem nesse meio tempo esperam na fila. */
/* App DEV (2026-12): apaga /tests inteiro (ensaios, curvas e index.csv) e grava
 * /tests/base_id.txt com o maior ID usado, para a numeracao nao recomecar. Os
 * logs ficam. *files = arquivos apagados, *last_id = ultimo ID mantido. */
StorageFs_Result_t StorageTask_EraseTests(uint32_t *files, uint32_t *last_id, uint32_t timeout_ms);

StorageFs_Result_t StorageTask_FsHash(const char *path, uint32_t *size, uint32_t *crc32,
                                      uint8_t sha256[32], uint32_t timeout_ms);

/* Corpo da tarefa (chamar de dentro de StartStorageTask() em main.c, dentro
 * do for(;;) — esta funcao JA e' o loop infinito, nunca retorna). Tenta
 * montar o cartao; se falhar, tenta de novo periodicamente (E005 — nunca
 * trava, so' descarta mensagens enquanto o cartao nao estiver pronto). */
void StorageTask_Run(void);

typedef struct {
    uint8_t  sd_mounted;
    uint32_t remount_attempts;
    uint32_t messages_processed;
    uint32_t messages_dropped;  /* fila cheia no momento de enfileirar */
    uint32_t messages_discarded_no_sd; /* fila ok, mas sem cartao montado */
    uint32_t write_errors;      /* f_write/f_open falhou (ex.: cartao removido) */

    /* Diagnostico de bancada (1a vez com cartao SD de verdade): separa onde
     * a montagem esta' falhando. card_detected espelha BSP_SD_IsDetected()
     * (1 = PD0 leu "presente") direto, fora do f_mount — se ficar 0 com o
     * cartao fisicamente inserido, e' deteccao (polaridade do switch/fiacao,
     * nao falta de pull-up). last_mount_fresult e' o FRESULT (ff.h) da
     * ultima tentativa de f_mount — 13 = FR_NO_FILESYSTEM (cartao detectado,
     * mas sem FAT valida: conferir exFAT vs FAT32, este build NAO suporta
     * exFAT, _FS_EXFAT=0 em ffconf.h). */
    uint8_t  card_detected;
    uint8_t  last_mount_fresult;

    /* Diagnostico de escrita (2026-10, write_errors subindo sem remocao do
     * cartao): write_errors sozinho nao diz ONDE na sequencia f_mkdir/
     * f_open/f_write/f_write("\n") falhou nem qual FRESULT (ff.h) exato
     * veio — last_write_step: 0=f_mkdir (ensure_dir_path, qualquer nivel),
     * 1=f_open, 2=f_write(linha), 3=f_write('\n'), 4=written!=len (escreveu
     * menos bytes que pedido, sem erro de FRESULT — last_write_fresult
     * nao e' valido nesse caso), 5=f_close/f_sync (ver comentario em
     * append_line() — se f_sync() falhar aqui, o lock do arquivo fica preso
     * e a PROXIMA tentativa deste mesmo arquivo falha em f_open com
     * FR_LOCKED=16, nao em f_close). Atencao: f_mkdir() retornando
     * FR_EXIST (diretorio ja' existe) e' esperado e NAO conta como falha
     * aqui. */
    uint8_t  last_write_step;
    uint8_t  last_write_fresult;

    /* Folga minima de pilha da storageTask (bytes), via
     * osThreadGetStackSpace() — storageTask ja' teve estouro real de pilha
     * nesta sessao (512->1024 palavras). _USE_LFN=2 (buffer dinamico de
     * 512B por chamada) + buffers locais de storage_format.c/storage_task.c
     * (varios char[16..256] por nivel de chamada) podem consumir bastante
     * em f_open/f_mkdir aninhados. Atualizado a cada volta do loop de
     * StorageTask_Run(); valor baixo (poucas centenas de bytes) indica
     * pilha T apertada mesmo sem o hook de overflow ter disparado. */
    uint32_t storage_task_stack_free_bytes;
} StorageTask_Stats_t;

/* Copia atomica (os campos sao uint32_t individuais; leitura de um campo
 * por vez do Live Watch e' segura mesmo sem lock). */
StorageTask_Stats_t StorageTask_GetStats(void);

#ifdef __cplusplus
}
#endif

#endif /* STORAGE_TASK_H */
